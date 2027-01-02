// A player's video: its name, its sidecar, which archive it is cut from, how its ranges are fitted to the
// pictures a cut can begin on, and how it is staged and published. The archives are MP4s written by hand
// (SyntheticMp4.h), so nothing here needs an encoder. Every game, player and number is made up.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace fs = std::filesystem;
using namespace hm::shifts;
namespace media = hm::media;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}
bool Holds(const absl::Status& status, absl::StatusCode code, const std::string& part) {
  return status.code() == code && status.message().find(part) != std::string_view::npos;
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-videos-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}
// A new directory on another filesystem than a path's, which the caller removes; no path where this host gives
// the test none it can write to.
fs::path ScratchOnAnotherFilesystem(const fs::path& beside) {
  struct stat here {
  }, there{};
  if (::stat(beside.c_str(), &here) != 0)
    return {};
  for (const char* root : {"/dev/shm", "/tmp", "/var/tmp"}) {
    std::string pattern = std::string(root) + "/shift-videos-XXXXXX";
    if (::stat(root, &there) == 0 && there.st_dev != here.st_dev && ::mkdtemp(pattern.data()))
      return pattern;
  }
  return {};
}
std::string Slurp(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}
void Spit(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// Every path below a directory, sorted, one a line.
std::string Tree(const fs::path& directory) {
  std::vector<std::string> paths;
  for (const auto& entry : fs::recursive_directory_iterator(directory))
    paths.push_back(entry.path().lexically_relative(directory).string());
  std::sort(paths.begin(), paths.end());
  std::string text;
  for (const std::string& path : paths)
    text += path + "\n";
  return text;
}

// How many descriptors this process has open, the one that counts them included.
size_t OpenDescriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    static_cast<void>(entry);
    ++count;
  }
  return count;
}

constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
constexpr char kStamp[] = "2026-12-29T19:30:02Z";
constexpr CorrectionSettings kCorrect{0.5, 6000};

// A minute at 30 pictures a second, an IDR picture every third of a second: H.264.
media::test::SyntheticMp4 Dense() {
  media::test::SyntheticMp4 shape;
  shape.pictures = 1800;
  shape.index_first = true;
  return shape;
}
// The same minute in HEVC with an IDR picture every three seconds and another key picture every second, as an
// archive whose IDR pictures are far apart.
media::test::SyntheticMp4 Sparse() {
  media::test::SyntheticMp4 shape = Dense();
  shape.hevc = true;
  shape.slice = [](uint32_t picture) { return picture % 90 == 0 ? 20 : picture % 30 == 0 ? 21 : 1; };
  return shape;
}
// A master of an older pipeline: an IDR picture every half second, and a parameter set that lets a decoder
// hold a picture back, so a cut ends with a whole group of pictures.
media::test::SyntheticMp4 Reordering() {
  media::test::SyntheticMp4 shape = Dense();
  shape.hevc = true;
  shape.slice = [](uint32_t picture) { return picture % 15 == 0 ? 19 : 1; };
  shape.sequence_sets[0].reorder = {1};
  return shape;
}

int game_count = 0;
// A game directory named game-a that holds one archive.
fs::path NewGame(
    const media::test::SyntheticMp4& shape = Dense(),
    const std::string& archive = kArchive,
    const std::string& name = "game-a") {
  static const fs::path scratch = Scratch();
  const fs::path game = scratch / ("root-" + std::to_string(++game_count)) / name;
  fs::create_directories(game);
  if (!archive.empty())
    Spit(game / archive, media::test::MakeSyntheticMp4(shape));
  return game;
}

struct S {
  int64_t start_ms, end_ms;
  double confidence = 1;
  bool inferred = false;
};
// An imported list of home:17. The shifts are given as positions in an archive that begins at `start_ms` of
// the game, and stand in the list in game time, as an import leaves them.
ShiftList Imported(const std::vector<S>& shifts, const std::string& archive = kArchive, int64_t start_ms = 0) {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.source.kind = "imported";
  list.source.format = "table";
  list.source.sha256 = std::string(64, 'a');
  if (!archive.empty()) {
    ArchiveRecord record;
    record.name = archive;
    record.start_time_ms = start_ms;
    list.source.archive = record;
    list.clock.origin_ns = start_ms * 1'000'000;
    list.clock.origin_source = "sidecar";
  }
  Player player;
  player.side = "home";
  player.number = "17";
  for (const S& given : shifts) {
    Shift shift;
    shift.start_ms = given.start_ms + start_ms;
    shift.end_ms = given.end_ms + start_ms;
    shift.confidence = given.confidence;
    shift.inferred = given.inferred;
    player.shifts.push_back(shift);
  }
  list.players.push_back(player);
  return list;
}

// Writes a document of the game's shift directory as a command does: under the lock.
void Save(const fs::path& game, const std::string& file, const std::string& bytes) {
  const auto lock = ShiftLock::Take(game, Waiting{});
  expect(lock.ok(), "The shift lock is taken: " + Said(lock.status()));
  if (lock.ok()) {
    const absl::Status saved = (*lock)->Save(file, bytes);
    expect(saved.ok(), file + " is saved: " + Said(saved));
  }
}
void SaveList(const fs::path& game, const ShiftList& list, const std::string& name = "imported-first") {
  const auto text = PrintShiftList(list);
  expect(text.ok(), "The list is one: " + Said(text.status()));
  if (text.ok())
    Save(game, name + ".json", *text);
}
// A game's corrections of home:17: each statement a kind (`on`, `span`, `shift`) and its span.
struct Said17 {
  std::string kind;
  int64_t start_ms, end_ms;
};
void WriteCorrections(const fs::path& game, const std::vector<Said17>& statements, int64_t revision = 1) {
  std::string text = "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": " + std::to_string(revision) +
      ", \"statements\": [";
  for (size_t i = 0; i < statements.size(); ++i) {
    const Said17& said = statements[i];
    text += std::string(i ? ", " : "") + "{\"action\": " + std::to_string(i + 1) + ", \"kind\": \"" +
        (said.kind == "on" ? "on\"" : "off\", \"scope\": \"" + said.kind + "\"") +
        ", \"side\": \"home\", \"number\": \"17\", \"start_ms\": " + std::to_string(said.start_ms) +
        ", \"end_ms\": " + std::to_string(said.end_ms) + ", \"created_utc\": \"2026-12-29T18:04:11Z\"}";
  }
  Save(game, kCorrectionsFileName, text + "]}\n");
}

VideoSourceRequest Request(const fs::path& game) {
  VideoSourceRequest request;
  request.game = game;
  request.game_id = "game-a";
  request.routes = {"program_4k", "program", "program_mobile", "stitched"};
  request.correct = kCorrect;
  return request;
}
// The baseline's values, with the lead-in and the tail a test asks for.
VideoSettings Video(int64_t lead_in_ms = 3000, int64_t tail_ms = 5000) {
  VideoSettings settings;
  settings.trim_to_play = true;
  settings.lead_in_ms = lead_in_ms;
  settings.tail_ms = tail_ms;
  settings.maximum_stoppage_ms = 60000;
  settings.merge_gap_ms = 0;
  settings.include_inferred = false;
  settings.minimum_confidence = 0.5;
  settings.routes = {"program_4k", "program", "program_mobile", "stitched"};
  return settings;
}
VideoExport How() {
  VideoExport how;
  how.patience = std::chrono::milliseconds(1000);
  how.created_utc = kStamp;
  return how;
}
// The steps an export told its caller, in their order: `copy publish`.
std::string Told(const std::vector<VideoStage>& stages) {
  std::string text;
  for (const VideoStage stage : stages)
    text += std::string(text.empty() ? "" : " ") +
        (stage == VideoStage::kCopy          ? "copy"
             : stage == VideoStage::kPublish ? "publish"
                                             : "discard");
  return text;
}
const PlayerKey kPlayer{"home", "17"};

// A sidecar's ranges and clips on one line each: `7000-30000@0 37000-55000@23000` and `1@0/0 4@23000/1`.
std::string Ranges(const VideoSidecar& sidecar) {
  std::string text;
  for (const VideoRange& range : sidecar.ranges)
    text += (text.empty() ? "" : " ") + std::to_string(range.start_ms) + "-" + std::to_string(range.end_ms) + "@" +
        std::to_string(range.at_ms);
  return text;
}
std::string Clips(const VideoSidecar& sidecar) {
  std::string text;
  for (const VideoClip& clip : sidecar.clips)
    text += (text.empty() ? "" : " ") + std::to_string(clip.shift) + "@" + std::to_string(clip.at_ms) + "/" +
        std::to_string(clip.range);
  return text;
}

// A plan of home:17 from a game's list, or what refuses it.
absl::StatusOr<PlayerVideoPlan> PlanOf(
    const fs::path& game,
    const VideoSettings& settings = Video(),
    Inclusion inclusion = Inclusion::kCertain) {
  const auto source = OpenVideoSource(Request(game));
  if (!source.ok())
    return source.status();
  return PlanPlayerVideo(*source, kPlayer, settings, inclusion);
}

// ---- Names ----------------------------------------------------------------------------------------------

void Names() {
  // The rule of the Highlights export, on the table its own test reads too.
  const std::vector<std::pair<std::string, std::string>> cases = {
#include "hstream/src/libs/shifts/testdata/file_component_cases.inc"
  };
  expect(cases.size() >= 20, "The table of names is read");
  for (const auto& [text, name] : cases)
    same(FileComponent(text), name, "the name of [" + text + "]");
  same(FileComponent(std::string("a\0b", 3)), "a_b", "a NUL is no part of a name");

  VideoName name{"game-a", "home", "17", "program_4k", 3, ""};
  same(VideoPrefix(name), "game-a-shifts-home-17-program_4k-3", "a player's video");
  name.form = "review";
  same(VideoPrefix(name), "game-a-shifts-home-17-program_4k-3-review", "a review file");
  name.generation = 1;
  same(VideoPrefix(name), "game-a-shifts-home-17-program_4k-1-review", "a game's first run");
  name.generation = 0;
  same(VideoPrefix(name), "game-a-shifts-home-17-program_4k-review", "an archive without a number");
  name = VideoName{"g", "away", "u1", "tracking", 44288, ""};
  same(VideoPrefix(name), "g-shifts-away-u1-tracking-44288", "a sweater without a number, a large run number");
  same(VideoFileName("p", 1), "p-v1.mp4", "the first version");
  same(VideoFileName("p", 120), "p-v120.mp4", "a later version");

  // No name this makes is one a scanner of a game directory would take: not the next run number's pattern,
  // not an archive, and no ending a camera's file has.
  const std::regex next_number("(?:.*[^-])?-([0-9]+)\\.(mp4|db|jsonl)(\\.hstream-pin)?");
  const std::regex ends_in_number(".*-[0-9]+");
  for (const std::string game : {"game-a", "game-7", "a-program_4k_output-with-audio-3", "2026-12-01", "left"})
    for (const std::string number : {"17", "07", "7", "u1", "00"})
      for (const std::string route : {"program_4k", "tracking", "stitched", "archive"})
        for (const int64_t generation : {int64_t{0}, int64_t{3}, int64_t{44288}})
          for (const std::string form : {"", "review"})
            for (const int64_t version : {int64_t{1}, int64_t{12}}) {
              const std::string prefix = VideoPrefix({game, "home", number, route, generation, form});
              const std::string file = VideoFileName(prefix, version);
              const std::string stem = file.substr(0, file.size() - 4);
              expect(!std::regex_match(file, next_number), file + " is not read as a run's number");
              expect(!std::regex_match(stem, ends_in_number), file + " does not end in a number");
              expect(
                  !std::regex_match(file + kVideoSidecarSuffix, next_number),
                  "Nor is its sidecar read as a run's number");
              expect(!hm::recording::ParsePublishedArchiveName(game, file), file + " is no archive of its game");
              expect(
                  stem.size() < 5 ||
                      (stem.substr(stem.size() - 4) != "left" && stem.substr(stem.size() - 5) != "right"),
                  file + " does not end as a camera's file does");
            }

  // The version a new video gets is one past the highest any entry has: a video, a sidecar, a picture that
  // somebody put under a video's stem, which another repository's cleaning removes with that video.
  const std::vector<std::string> entries = {"p-v1.mp4",    "p-v2.mp4.hstream-shift-video.json",
                                            "p-v10.png",   "p-review-v40.mp4",
                                            "p-v3",        "p-v4x.mp4",
                                            "px-v9.mp4",   "p-v.mp4",
                                            "p-v0007.mp4", "p-v1234567890.mp4",
                                            "q-v99.mp4",   "p-v",
                                            "p",           "p-v5-v80.mp4",
                                            "p-V70.mp4",   "ap-v60.mp4",
                                            "p-v-50.mp4",  "p-v 30.mp4",
                                            "p_v20.mp4",   ".p-v90.mp4"};
  expect(HighestVersion(entries, "p") == 10, "The highest version of a prefix is 10: a picture's counts");
  expect(HighestVersion(entries, "p-review") == 40, "A review file has versions of its own");
  expect(HighestVersion(entries, "q") == 99 && HighestVersion(entries, "px") == 9, "Other prefixes");
  expect(HighestVersion(entries, "p-v5") == 80, "A prefix that ends as a version does");
  expect(HighestVersion(entries, "r") == 0 && HighestVersion({}, "p") == 0, "No entry, no version");
  expect(
      HighestVersion({"p-v3"}, "p") == 3 && HighestVersion({"p-v4."}, "p") == 4, "A name that ends with its version");
  expect(HighestVersion({"p-v123456789.mp4"}, "p") == 123456789, "Nine digits are a version");
  expect(HighestVersion({"p-v1234567890.mp4"}, "p") == 0, "Ten are none");
}

// ---- The sidecar ----------------------------------------------------------------------------------------

VideoSidecar Sidecar() {
  VideoSidecar sidecar;
  sidecar.side = "home";
  sidecar.number = "17";
  sidecar.form = "copy";
  sidecar.created_utc = kStamp;
  sidecar.duration_ms = 7000;
  sidecar.plan_sha256 = std::string(64, 'b');
  sidecar.archive_name = kArchive;
  sidecar.archive_size = 16'000'000'000;
  sidecar.archive_frames = 299998;
  sidecar.archive_start_time_ms = 300000;
  sidecar.list_name = "shifts-3.json";
  sidecar.list_sha256 = std::string(64, 'c');
  sidecar.corrections_revision = 12;
  sidecar.ranges = {{809240, 813240, 0}, {900000, 903000, 4000}};
  sidecar.clips = {
      {4, "shift:home:17:812", 1, 812500, 871000, 0, 3260, "Shift 4 of 14 \xC2\xB7 Period 1"},
      {6, "shift:home:17:901", 0, 901000, 950000, 1, 5000, "Shift 6 of 14"}};
  return sidecar;
}

void Sidecars() {
  const VideoSidecar sidecar = Sidecar();
  expect(ValidateVideoSidecar(sidecar).ok(), "The sidecar holds: " + Said(ValidateVideoSidecar(sidecar)));
  const auto text = PrintVideoSidecar(sidecar);
  expect(text.ok(), "It is written: " + Said(text.status()));
  // The document, member by member.
  same(
      *text,
      "{\n  \"schema\" : \"hstream-shift-video-v1\",\n  \"side\" : \"home\",\n  \"number\" : \"17\",\n"
      "  \"form\" : \"copy\",\n  \"created_utc\" : \"2026-12-29T19:30:02Z\",\n  \"duration_ms\" : 7000,\n"
      "  \"plan_sha256\" : \"" +
          std::string(64, 'b') +
          "\",\n  \"archive\" : {\n    \"name\" : \"game-a-program_4k_output-with-audio-3.mp4\",\n"
          "    \"size\" : 16000000000,\n    \"frames\" : 299998,\n    \"start_time_ms\" : 300000\n  },\n"
          "  \"list\" : {\n    \"name\" : \"shifts-3.json\",\n    \"sha256\" : \"" +
          std::string(64, 'c') +
          "\"\n  },\n  \"corrections_revision\" : 12,\n  \"ranges\" : [\n    {\n      \"start_ms\" : 809240,\n"
          "      \"end_ms\" : 813240,\n      \"at_ms\" : 0\n    },\n    {\n      \"start_ms\" : 900000,\n"
          "      \"end_ms\" : 903000,\n      \"at_ms\" : 4000\n    }\n  ],\n  \"clips\" : [\n    {\n"
          "      \"shift\" : 4,\n      \"id\" : \"shift:home:17:812\",\n      \"period\" : 1,\n"
          "      \"stay_ms\" : [\n        812500,\n        871000\n      ],\n      \"range\" : 0,\n"
          "      \"at_ms\" : 3260,\n      \"title\" : \"Shift 4 of 14 \xC2\xB7 Period 1\"\n    },\n    {\n"
          "      \"shift\" : 6,\n      \"id\" : \"shift:home:17:901\",\n      \"stay_ms\" : [\n        901000,\n"
          "        950000\n      ],\n      \"range\" : 1,\n      \"at_ms\" : 5000,\n"
          "      \"title\" : \"Shift 6 of 14\"\n    }\n  ]\n}\n",
      "the sidecar's text");
  const auto read = ParseVideoSidecar(*text);
  expect(read.ok(), "It is read back: " + Said(read.status()));
  const auto again = PrintVideoSidecar(*read);
  expect(again.ok() && *again == *text, "What is read back is what was written");
  expect(read->clips[0].period == 1 && read->clips[1].period == 0, "A clip without a period has none");

  // A position in the video is game time through the range that holds it.
  expect(GameTimeAt(sidecar, 0) == 809240 && GameTimeAt(sidecar, 3260) == 812500, "The first range");
  expect(GameTimeAt(sidecar, 3999) == 813239, "Its last millisecond");
  expect(GameTimeAt(sidecar, 4000) == 900000 && GameTimeAt(sidecar, 6999) == 902999, "The second range");
  expect(
      !GameTimeAt(sidecar, 7000) && !GameTimeAt(sidecar, -1) && !GameTimeAt(sidecar, 1'000'000), "Outside the video");

  // Each rule, by the member it names and what it says the member has to be.
  struct Fault {
    std::string says;
    void (*change)(VideoSidecar*);
  };
  const std::string day = " must be a whole number from 0 to 86400000";
  const std::string count = " must be a whole number from 0 to 1099511627776";
  const std::string hash = " must be a SHA-256 as 64 hexadecimal digits";
  const std::string file = " must be a file's name without a path";
  const std::string form = "form must name what the video is: copy or review";
  const std::string follows = " must be where the range before it ends in the video";
  const std::string id = " must be shift:SIDE:NUMBER:SECOND of the video's player and the second its stay begins in";
  const std::string inside = " must lie in the clip's range";
  const std::string line = " must be a line of at most 255 bytes";
  const std::vector<Fault> faults = {
      {"side must be home or away", [](VideoSidecar* s) { s->side = "guest"; }},
      {"number must be a player's number: one or two digits, or u1 to u9", [](VideoSidecar* s) { s->number = "117"; }},
      {form, [](VideoSidecar* s) { s->form = "A copy"; }},
      {form, [](VideoSidecar* s) { s->form.clear(); }},
      {form, [](VideoSidecar* s) { s->form = std::string(17, 'a'); }},
      {"created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ",
       [](VideoSidecar* s) { s->created_utc = "yesterday"; }},
      {"duration_ms must be a whole number from 1 to 86400000", [](VideoSidecar* s) { s->duration_ms = 0; }},
      {"duration_ms must be the length of the ranges together", [](VideoSidecar* s) { s->duration_ms = 7001; }},
      {"plan_sha256" + hash, [](VideoSidecar* s) { s->plan_sha256 = "abc"; }},
      {"archive.name" + file, [](VideoSidecar* s) { s->archive_name = "a/b.mp4"; }},
      {"archive.name" + file, [](VideoSidecar* s) { s->archive_name.clear(); }},
      // A sidecar is JSON, as a list is: a name in another encoding than UTF-8 is said to be that.
      {"archive.name must be UTF-8", [](VideoSidecar* s) { s->archive_name = "game-\xE9-program-3.mp4"; }},
      {"archive.size must be a whole number from 0 to 9007199254740992", [](VideoSidecar* s) { s->archive_size = -1; }},
      {"archive.size must be a whole number from 0 to 9007199254740992",
       [](VideoSidecar* s) { s->archive_size = (int64_t{1} << 53) + 1; }},
      {"archive.frames" + count, [](VideoSidecar* s) { s->archive_frames = -1; }},
      {"archive.start_time_ms" + day, [](VideoSidecar* s) { s->archive_start_time_ms = 86'400'001; }},
      {"archive.start_time_ms" + day, [](VideoSidecar* s) { s->archive_start_time_ms = -1; }},
      {"list.name" + file, [](VideoSidecar* s) { s->list_name = ".."; }},
      {"list.name must be UTF-8", [](VideoSidecar* s) { s->list_name = "imported-\xC3.json"; }},
      {"list.sha256" + hash, [](VideoSidecar* s) { s->list_sha256 = std::string(64, 'G'); }},
      {"corrections_revision" + count, [](VideoSidecar* s) { s->corrections_revision = -1; }},
      {"ranges must hold from 1 to 4096 entries", [](VideoSidecar* s) { s->ranges.clear(); }},
      {"ranges must hold from 1 to 4096 entries",
       [](VideoSidecar* s) { s->ranges.assign(kMaximumVideoRanges + 1, s->ranges[0]); }},
      {"ranges[0].start_ms" + day, [](VideoSidecar* s) { s->ranges[0].start_ms = -1; }},
      {"ranges[1].end_ms must be after ranges[1].start_ms", [](VideoSidecar* s) { s->ranges[1].end_ms = 900000; }},
      {"ranges[1].end_ms" + day, [](VideoSidecar* s) { s->ranges[1].end_ms = 86'400'001; }},
      {"ranges[0].at_ms must be 0: the first range begins the video", [](VideoSidecar* s) { s->ranges[0].at_ms = 1; }},
      {"ranges[1].at_ms" + follows, [](VideoSidecar* s) { s->ranges[1].at_ms = 4001; }},
      {"ranges[1].at_ms" + follows, [](VideoSidecar* s) { s->ranges[1].at_ms = 3999; }},
      {"clips holds more than 4096 entries",
       [](VideoSidecar* s) { s->clips.assign(kMaximumVideoClips + 1, s->clips[0]); }},
      {"clips[0].shift must be a whole number from 1 to 1099511627776", [](VideoSidecar* s) { s->clips[0].shift = 0; }},
      {"clips[0].period must be a whole number from 0 to 99", [](VideoSidecar* s) { s->clips[0].period = 100; }},
      {"clips[0].period must be a whole number from 0 to 99", [](VideoSidecar* s) { s->clips[0].period = -1; }},
      {"clips[0].stay_ms[0]" + day, [](VideoSidecar* s) { s->clips[0].stay_start_ms = -5; }},
      {"clips[0].stay_ms[1]" + day, [](VideoSidecar* s) { s->clips[0].stay_end_ms = 86'400'001; }},
      {"clips[0].stay_ms[1] must be after clips[0].stay_ms[0]",
       [](VideoSidecar* s) { s->clips[0].stay_end_ms = 812500; }},
      {"clips[0].id" + id, [](VideoSidecar* s) { s->clips[0].id = "shift:home:17:813"; }},
      {"clips[0].id" + id, [](VideoSidecar* s) { s->clips[0].id = "shift:away:17:812"; }},
      {"clips[1].id" + id, [](VideoSidecar* s) { s->clips[1].id = "shift:home:71:901"; }},
      {"clips[1].range must be a whole number from 0 to 1", [](VideoSidecar* s) { s->clips[1].range = 2; }},
      {"clips[1].range must be a whole number from 0 to 1", [](VideoSidecar* s) { s->clips[1].range = -1; }},
      {"clips[1].at_ms" + inside, [](VideoSidecar* s) { s->clips[1].at_ms = 3999; }},
      {"clips[0].at_ms" + inside, [](VideoSidecar* s) { s->clips[0].at_ms = 4000; }},
      {"clips[1].at_ms" + inside, [](VideoSidecar* s) { s->clips[1].at_ms = 7000; }},
      {"clips[0].title" + line, [](VideoSidecar* s) { s->clips[0].title.clear(); }},
      {"clips[0].title" + line, [](VideoSidecar* s) { s->clips[0].title = "two\nlines"; }},
      {"clips[0].title" + line, [](VideoSidecar* s) { s->clips[0].title = std::string(256, 'x'); }},
      // The middle point of a title as one byte of Latin-1, which is no UTF-8.
      {"clips[0].title" + line, [](VideoSidecar* s) { s->clips[0].title = "Shift 4 of 14 \xB7 Period 1"; }},
  };
  for (const Fault& fault : faults) {
    VideoSidecar changed = sidecar;
    fault.change(&changed);
    const absl::Status rules = ValidateVideoSidecar(changed);
    expect(
        absl::IsInvalidArgument(rules) && rules.message() == fault.says,
        "A sidecar that breaks a rule is refused with [" + fault.says + "]: " + Said(rules));
    expect(!PrintVideoSidecar(changed).ok(), "And is not written");
  }
  // The edges that hold.
  VideoSidecar edge = sidecar;
  edge.clips[0].at_ms = 3999;
  edge.clips[1].at_ms = 6999;
  edge.clips[0].title = std::string(255, 'x');
  edge.clips[0].period = 99;
  edge.corrections_revision = 0;
  edge.form = "review";
  expect(ValidateVideoSidecar(edge).ok(), "The edges hold: " + Said(ValidateVideoSidecar(edge)));
  // A form of sixteen letters, an archive of no byte and no picture or of two to the power of 53 bytes, a
  // video of one millisecond that begins the game, a stay that ends with the day, the first period.
  edge.form = std::string(16, 'a');
  edge.archive_size = 0;
  edge.archive_frames = 0;
  edge.archive_start_time_ms = 0;
  expect(ValidateVideoSidecar(edge).ok(), "More edges hold: " + Said(ValidateVideoSidecar(edge)));
  edge.archive_size = int64_t{1} << 53;
  edge.archive_start_time_ms = 86'400'000;
  edge.clips[0].period = 0;
  edge.clips[0].stay_end_ms = 86'400'000;
  expect(ValidateVideoSidecar(edge).ok(), "And the upper ones: " + Said(ValidateVideoSidecar(edge)));
  VideoSidecar least = sidecar;
  least.duration_ms = 1;
  least.ranges = {{0, 1, 0}};
  least.clips.clear();
  expect(ValidateVideoSidecar(least).ok(), "A video of a millisecond: " + Said(ValidateVideoSidecar(least)));
  least.ranges = {{86'399'999, 86'400'000, 0}};
  expect(ValidateVideoSidecar(least).ok(), "The last millisecond of a day: " + Said(ValidateVideoSidecar(least)));
  // A stay that begins with the game, and a title of 255 bytes in letters of two.
  least.ranges = {{0, 1, 0}};
  std::string accented;
  for (int i = 0; i < 127; ++i)
    accented += "\xC3\xA9";
  least.clips = {{1, "shift:home:17:0", 0, 0, 1, 0, 0, accented + "x"}};
  expect(ValidateVideoSidecar(least).ok(), "A stay from the game's start: " + Said(ValidateVideoSidecar(least)));
  least.clips[0].title = accented + "\xC3\xA9";
  same(
      std::string(ValidateVideoSidecar(least).message()),
      "clips[0].title must be a line of at most 255 bytes",
      "a title of 128 letters in 256 bytes");
  edge.clips.clear();
  expect(ValidateVideoSidecar(edge).ok(), "A sidecar may hold no clip");

  // What is no sidecar, in the words a reader says it.
  expect(absl::IsDataLoss(ParseVideoSidecar("{").status()), "A text that is not JSON");
  const auto refusal = [](const std::string& text) {
    const auto read = ParseVideoSidecar(text);
    return absl::IsInvalidArgument(read.status()) ? std::string(read.status().message()) : Said(read.status());
  };
  const std::string reads = ", and this build reads hstream-shift-video-v1";
  same(refusal("[]"), "is not a shift video's sidecar: it is not an object", "a document that is no object");
  same(
      refusal("{\"schema\": \"hstream-shift-video-v2\"}"),
      "is not a shift video's sidecar this build reads: its schema is hstream-shift-video-v2" + reads,
      "another schema is refused by its name");
  same(
      refusal("{\"schema\": 1}"),
      "is not a shift video's sidecar: it has no schema" + reads,
      "a schema that is no text");
  same(refusal("{}"), "is not a shift video's sidecar: it has no schema" + reads, "a document without a schema");
  same(
      refusal("{\"schema\": \"SOMEBODY's file\"}"),
      "is not a shift video's sidecar: its schema is no schema's name" + reads,
      "a schema that is no schema's name is not repeated");
  // A count is at most two to the power of 40, and a text is read up to 1024 bytes before its rule is asked.
  const int64_t most = int64_t{1} << 40;
  VideoSidecar counts = sidecar;
  counts.corrections_revision = counts.archive_frames = counts.clips[0].shift = most;
  expect(ValidateVideoSidecar(counts).ok(), "The highest counts hold: " + Said(ValidateVideoSidecar(counts)));
  counts.corrections_revision = most + 1;
  same(
      std::string(ValidateVideoSidecar(counts).message()),
      "corrections_revision must be a whole number from 0 to 1099511627776",
      "a revision past the highest");
  counts.corrections_revision = most;
  counts.archive_frames = most + 1;
  same(
      std::string(ValidateVideoSidecar(counts).message()),
      "archive.frames must be a whole number from 0 to 1099511627776",
      "more pictures than a count holds");
  counts.archive_frames = most;
  counts.clips[0].shift = most + 1;
  same(
      std::string(ValidateVideoSidecar(counts).message()),
      "clips[0].shift must be a whole number from 1 to 1099511627776",
      "a shift's number past the highest");
  const auto with_title = [&](size_t bytes) {
    std::string longer = *text;
    const std::string title = "\"title\" : \"Shift 6 of 14\"";
    longer.replace(longer.find(title), title.size(), "\"title\" : \"" + std::string(bytes, 'x') + "\"");
    return refusal(longer);
  };
  same(with_title(1024), "clips[1].title must be a line of at most 255 bytes", "a title of 1024 bytes meets its rule");
  same(with_title(1025), "clips[1].title must be text of at most 1024 bytes", "one of 1025 bytes is not read");
  // A sidecar larger than a megabyte is not written: 4096 clips with titles of 255 bytes are.
  VideoSidecar large = sidecar;
  large.clips.assign(kMaximumVideoClips, sidecar.clips[0]);
  for (VideoClip& clip : large.clips)
    clip.title = std::string(255, 'x');
  const auto too_large = PrintVideoSidecar(large);
  expect(
      absl::IsInvalidArgument(too_large.status()) &&
          too_large.status().message() ==
              "the sidecar is larger than a shift video's sidecar may be (1048576 bytes at most)",
      "A sidecar of more than a megabyte: " + Said(too_large.status()));
  // A member that is missing is named by its place in the document.
  const auto without = [&](const std::string& member) {
    std::string less = *text;
    less.replace(less.find(member), member.size(), "");
    return refusal(less);
  };
  same(without("\"form\" : \"copy\","), "form is missing", "a member of the document");
  same(without("\"size\" : 16000000000,"), "archive.size is missing", "a member of the archive");
  same(without("\"name\" : \"shifts-3.json\","), "list.name is missing", "a member of the list");
  same(without("\"start_ms\" : 900000,"), "ranges[1].start_ms is missing", "a member of a range");
  same(without("\"shift\" : 4,"), "clips[0].shift is missing", "a member of a clip");
  same(without("        812500,\n"), "clips[0].stay_ms must be the stay's start and its end", "a stay of one number");
  // A member written another way: a stay of three numbers, a stay's edge that is text, and a text whose members
  // are all there and break a rule, which a reader refuses as a writer does.
  const auto with = [&](const std::string& member, const std::string& other) {
    std::string changed = *text;
    changed.replace(changed.find(member), member.size(), other);
    return refusal(changed);
  };
  same(
      with("        812500,\n", "        812500,\n        812600,\n"),
      "clips[0].stay_ms holds more than 2 entries",
      "a stay of three numbers");
  same(
      with("        812500,\n", "        \"812500\",\n"),
      "clips[0].stay_ms[0] must be a whole number",
      "a start in text");
  same(
      with("        871000\n", "        \"871000\"\n"), "clips[0].stay_ms[1] must be a whole number", "an end in text");
  same(with("\"side\" : \"home\"", "\"side\" : \"guest\""), "side must be home or away", "a rule broken in a text");
  same(
      with("\"at_ms\" : 4000", "\"at_ms\" : 4001"),
      "ranges[1].at_ms must be where the range before it ends in the video",
      "ranges that do not tile, in a text");
  same(
      Said(ParseVideoSidecar("{").status()).substr(0, 24),
      "DATA_LOSS: is not JSON: ",
      "what is said of what is not JSON");
  same(
      refusal(std::string(kMaximumVideoSidecarBytes + 1, ' ')),
      "is larger than a shift video's sidecar (1048576 bytes at most)",
      "a text larger than a sidecar");
  // Members this build does not know are passed over.
  std::string more = *text;
  more.replace(more.find("\"side\""), 0, "\"later\" : {\"a\": [1, 2]},\n  ");
  expect(ParseVideoSidecar(more).ok(), "A member of a later build is passed over");
  // The clips have to be there, also where another member holds what they held.
  std::string renamed = *text;
  renamed.replace(renamed.find("\"clips\""), 7, "\"clipz\"");
  same(Said(ParseVideoSidecar(renamed).status()), "INVALID_ARGUMENT: clips is missing", "a sidecar without clips");
  // From a file: a fault carries the file's path, and a file that is not there is NotFound.
  const fs::path directory = Scratch();
  Spit(directory / "a.json", *text);
  Spit(directory / "b.json", "{\"schema\": \"other\"}");
  expect(ReadVideoSidecar(directory / "a.json").ok(), "A sidecar is read from its file");
  const auto refused = ReadVideoSidecar(directory / "b.json");
  expect(
      absl::IsInvalidArgument(refused.status()) &&
          refused.status().message().substr(0, (directory / "b.json").string().size() + 2) ==
              (directory / "b.json").string() + ": ",
      "A fault names the file: " + Said(refused.status()));
  expect(absl::IsNotFound(ReadVideoSidecar(directory / "c.json").status()), "A file that is not there");
}

// ---- Which archive, and where it begins --------------------------------------------------------------------

void Sources() {
  // A list that is larger than a list may be is not read, and the refusal names the file.
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}));
    const fs::path list = game / "_hockeymon" / "shifts" / "imported-first.json";
    Spit(list, std::string(kMaximumShiftListBytes + 1, ' '));
    const auto source = OpenVideoSource(Request(game));
    same(
        Said(source.status()),
        "INVALID_ARGUMENT: " + list.string() + " is larger than a shift list (4194304 bytes at most)",
        "a list of more than four megabytes");
  }
  // The list's own archive, and its start as the list has it.
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}, kArchive, 300000));
    const auto source = OpenVideoSource(Request(game));
    expect(source.ok(), "A game with a list and its archive: " + Said(source.status()));
    if (source.ok()) {
      same(source->archive_name, kArchive, "the list's own archive");
      same(source->route + " " + std::to_string(source->generation), "program_4k 3", "its route and number");
      expect(
          source->times.start_ms == 300000 && source->times.first_ms == 300000 && source->times.end_ms == 360000,
          "The archive's minute on the game's clock");
      same(source->start_source, "sidecar", "where the list read its start");
      same(source->list_name, "imported-first", "the list");
      expect(
          source->list_sha256 == json::Sha256Hex(Slurp(ListPath(game, "imported-first"))) &&
              source->corrections_sha256.empty() && source->corrections_revision == 0 && source->notes.empty(),
          "The list's hash, and no corrections");
      expect(source->index.video.samples() == 1800, "The archive's index is read");
    }
    // A sidecar that states another start, which Highlights can write, is said and not used.
    Spit(game / (std::string(kArchive) + ".hstream-archive.json"), "{\"schema\": 1, \"start_time_ms\": 123000}\n");
    const auto noted = OpenVideoSource(Request(game));
    expect(
        noted.ok() && noted->times.start_ms == 300000 && noted->notes.size() == 1 &&
            noted->notes[0] ==
                "the sidecar of " + std::string(kArchive) +
                    " states another start, 00:02:03.000, which is not used: the list's clock begins at 00:05:00.000",
        "A sidecar with another start: " +
            (noted.ok() && !noted->notes.empty() ? noted->notes[0] : Said(noted.status())));
    Spit(game / (std::string(kArchive) + ".hstream-archive.json"), "{\"schema\": 1, \"start_time_ms\": 300000}\n");
    expect(OpenVideoSource(Request(game))->notes.empty(), "A sidecar with the list's start is nothing to say");
  }
  // An archive that is not the file the list knew.
  {
    const fs::path game = NewGame();
    ShiftList list = Imported({{10000, 25000}});
    list.source.archive->size = static_cast<int64_t>(fs::file_size(game / kArchive)) + 1;
    SaveList(game, list);
    expect(
        Holds(OpenVideoSource(Request(game)).status(), absl::StatusCode::kFailedPrecondition, "it is another file"),
        "An archive of another size: " + Said(OpenVideoSource(Request(game)).status()));
    list.source.archive->size = static_cast<int64_t>(fs::file_size(game / kArchive));
    list.source.archive->frames = 1799;
    SaveList(game, list);
    expect(
        Holds(
            OpenVideoSource(Request(game)).status(),
            absl::StatusCode::kFailedPrecondition,
            "has 1800 pictures and had 1799 when the list was made: it is another file"),
        "An archive of another length: " + Said(OpenVideoSource(Request(game)).status()));
    list.source.archive->frames = 1800;
    SaveList(game, list);
    expect(OpenVideoSource(Request(game)).ok(), "The size and the pictures the list recorded");
    // A list that names its archive and states no origin of its clock: the archive still has to be the file the
    // list knew, its start is read as an import reads one, and nothing calls it another run's.
    list.clock.origin_ns.reset();
    list.clock.origin_source.clear();
    SaveList(game, list);
    Spit(game / (std::string(kArchive) + ".hstream-archive.json"), "{\"schema\": 1, \"start_time_ms\": 123000}\n");
    const auto unstated = OpenVideoSource(Request(game));
    expect(
        unstated.ok() && unstated->times.start_ms == 123000 && unstated->start_source == "sidecar" &&
            unstated->notes.empty(),
        "The list's own archive under a list without an origin: " +
            (unstated.ok() ? unstated->start_source + ", " + std::to_string(unstated->notes.size()) + " notes"
                           : Said(unstated.status())));
    list.source.archive->size = static_cast<int64_t>(fs::file_size(game / kArchive)) + 1;
    SaveList(game, list);
    expect(
        Holds(OpenVideoSource(Request(game)).status(), absl::StatusCode::kFailedPrecondition, "it is another file"),
        "And of another size under such a list: " + Said(OpenVideoSource(Request(game)).status()));
  }
  // The first of the routes that the list's run has, the kind asked for, and a file named.
  {
    const fs::path game = NewGame();
    for (const char* other :
         {"game-a-program_8k_output-with-audio-3.mp4",
          "game-a-stitched_output-with-audio-3.mp4",
          "game-a-program_mobile_output-with-audio-3.mp4",
          "game-a-program_4k_output-with-audio-4.mp4",
          "game-a-program_4k_output-with-audio--trial-3.mp4"})
      fs::copy_file(game / kArchive, game / other);
    SaveList(game, Imported({{10000, 25000}}, kArchive, 300000));
    same(OpenVideoSource(Request(game))->archive_name, kArchive, "the 4K copy stands first among the routes");
    VideoSourceRequest request = Request(game);
    request.routes = {"stitched", "program_4k"};
    same(OpenVideoSource(request)->archive_name, "game-a-stitched_output-with-audio-3.mp4", "another order of routes");
    request = Request(game);
    request.route = "program";
    auto source = OpenVideoSource(request);
    expect(source.ok(), "The master of the list's run: " + Said(source.status()));
    if (source.ok()) {
      same(source->archive_name, "game-a-program_8k_output-with-audio-3.mp4", "the master by its kind");
      same(source->route, "program_8k", "its route as its name spells it");
      // Another archive of the list's own run begins where the list's clock does.
      expect(source->times.start_ms == 300000 && source->notes.empty(), "It begins with the list's run");
    }
    request.route = "program_mobile";
    same(OpenVideoSource(request)->archive_name, "game-a-program_mobile_output-with-audio-3.mp4", "the mobile copy");
    // An archive of another run is taken only by its name, and its start is read as an import reads one.
    request = Request(game);
    request.archive = "game-a-program_4k_output-with-audio-4.mp4";
    expect(
        Holds(OpenVideoSource(request).status(), absl::StatusCode::kFailedPrecondition, "No start is assumed") &&
            Holds(
                OpenVideoSource(request).status(),
                absl::StatusCode::kFailedPrecondition,
                "a video is cut only from an archive whose start is known"),
        "Another run's archive without a recorded start: " + Said(OpenVideoSource(request).status()));
    Spit(
        game / "game-a-program_4k_output-with-audio-4.mp4.hstream-archive.json",
        "{\"schema\": 1, \"start_time_ms\": 5000}\n");
    source = OpenVideoSource(request);
    expect(source.ok(), "Another run's archive with a sidecar: " + Said(source.status()));
    if (source.ok()) {
      expect(source->times.start_ms == 5000 && source->generation == 4, "It begins where its sidecar says");
      same(source->start_source, "sidecar", "where its start was read");
      expect(
          !source->notes.empty() &&
              source->notes.back() ==
                  "game-a-program_4k_output-with-audio-4.mp4 is not an archive of the list's own "
                  "run: it is taken to be on the list's clock",
          "It is said that the clock is taken to be the list's");
    }
    // An archive with the run's number and another label is another run's.
    request.archive = "game-a-program_4k_output-with-audio--trial-3.mp4";
    expect(absl::IsFailedPrecondition(OpenVideoSource(request).status()), "A label makes another run");
    // A path into the game directory is taken for its last part; a path elsewhere is refused.
    request.archive = (game / kArchive).string();
    same(OpenVideoSource(request)->archive_name, kArchive, "an archive named by its path in the game");
    request.archive = (game.parent_path() / kArchive).string();
    expect(
        Holds(
            OpenVideoSource(request).status(),
            absl::StatusCode::kInvalidArgument,
            "is not a file of the game directory"),
        "An archive outside the game");
    request.archive = "no-such-file.mp4";
    expect(
        Holds(
            OpenVideoSource(request).status(),
            absl::StatusCode::kNotFound,
            "no-such-file.mp4 is not in the game directory"),
        "An archive that is not there");
    fs::create_directory(game / "a-directory.mp4");
    request.archive = "a-directory.mp4";
    expect(absl::IsNotFound(OpenVideoSource(request).status()), "A directory is no archive");
    // Two archives of one kind for one run: the master under both of its names.
    fs::copy_file(game / kArchive, game / "game-a-tracking_output-with-audio-3.mp4");
    request = Request(game);
    request.route = "program";
    same(
        Said(OpenVideoSource(request).status()),
        "INVALID_ARGUMENT: the run of the list imported-first has more than one program archive: name one of "
        "game-a-program_8k_output-with-audio-3.mp4, game-a-tracking_output-with-audio-3.mp4 with --archive",
        "two masters of one run");
    // A kind the run has none of.
    fs::remove(game / "game-a-stitched_output-with-audio-3.mp4");
    request.route = "stitched";
    same(
        Said(OpenVideoSource(request).status()),
        "NOT_FOUND: the run of the list imported-first has no stitched archive in the game directory",
        "a kind the run has no archive of");
    // The run has archives, none of a kind that is asked for among the routes, and the list's own is gone.
    fs::remove(game / kArchive);
    request = Request(game);
    request.routes = {"stitched"};
    same(
        Said(OpenVideoSource(request).status()),
        "NOT_FOUND: the run of the list imported-first has no archive of the kinds a video is cut from in the game "
        "directory: name one with --archive",
        "a run with archives of other kinds only");
  }
  // A list whose archive is gone, and one that names none.
  {
    const fs::path game = NewGame(Dense(), "");
    SaveList(game, Imported({{10000, 25000}}));
    const std::string gone =
        "NOT_FOUND: no archive of the run of the list imported-first is in the game directory: name the archive to "
        "cut from with --archive";
    same(Said(OpenVideoSource(Request(game)).status()), gone, "a list whose archive is not there");
    // The same where the archive it names was named as no archive is: the list still names one.
    SaveList(game, Imported({{10000, 25000}}, "a recording.mp4"));
    same(Said(OpenVideoSource(Request(game)).status()), gone, "a list whose archive of no run is not there");
    SaveList(game, Imported({{10000, 25000}}, ""));
    expect(
        Holds(
            OpenVideoSource(Request(game)).status(),
            absl::StatusCode::kNotFound,
            "the list imported-first names no archive: name the one to cut from with --archive"),
        "A list on game time that names no archive: " + Said(OpenVideoSource(Request(game)).status()));
    // Named, its start has to be recorded: here by its sidecar.
    Spit(game / kArchive, media::test::MakeSyntheticMp4(Dense()));
    Spit(game / (std::string(kArchive) + ".hstream-archive.json"), "{\"schema\": 1, \"start_time_ms\": 2000}\n");
    VideoSourceRequest request = Request(game);
    request.archive = kArchive;
    const auto source = OpenVideoSource(request);
    expect(source.ok() && source->times.start_ms == 2000, "A list without an archive, cut from one that is named");
    // No list at all, and a list that is asked for and not there.
    const fs::path empty = NewGame();
    expect(absl::IsNotFound(OpenVideoSource(Request(empty)).status()), "A game without a list");
    request = Request(game);
    request.list = "imported-other";
    expect(absl::IsNotFound(OpenVideoSource(request).status()), "A list the game does not have");
    request.list = "not a name";
    expect(absl::IsInvalidArgument(OpenVideoSource(request).status()), "What is no list's name");
  }
  // A master of an older pipeline, named without the game's id, and a file named as no archive is.
  {
    const fs::path game = NewGame(Dense(), "tracking_output-with-audio-1.mp4");
    SaveList(game, Imported({{10000, 25000}}, "tracking_output-with-audio-1.mp4", 60000));
    auto source = OpenVideoSource(Request(game));
    expect(source.ok(), "A master without the game's id: " + Said(source.status()));
    if (source.ok())
      same(source->route + " " + std::to_string(source->generation), "tracking 1", "its route and number");
    const fs::path other = NewGame(Dense(), "a recording.mp4");
    SaveList(other, Imported({{10000, 25000}}, "a recording.mp4", 60000));
    source = OpenVideoSource(Request(other));
    expect(source.ok(), "A file named as no archive is: " + Said(source.status()));
    if (source.ok())
      same(source->route + " " + std::to_string(source->generation), "archive 0", "it is called an archive");
    VideoSourceRequest request = Request(other);
    request.route = "program_4k";
    expect(absl::IsNotFound(OpenVideoSource(request).status()), "It is of no kind");
    // The master without the game's id is found by its kind all the same.
    request = Request(game);
    request.route = "program";
    same(OpenVideoSource(request)->archive_name, "tracking_output-with-audio-1.mp4", "an older master by its kind");
    // A list whose archive is named as none is of no run: an archive without a number and without a label is
    // not of its run. It is not taken among the routes, and named, it needs a start of its own.
    const std::string unnumbered = "game-a-program_4k_output-with-audio.mp4";
    fs::copy_file(other / "a recording.mp4", other / unnumbered);
    same(OpenVideoSource(Request(other))->archive_name, "a recording.mp4", "the list's own archive, of no run");
    request = Request(other);
    request.archive = unnumbered;
    expect(
        Holds(
            OpenVideoSource(request).status(),
            absl::StatusCode::kFailedPrecondition,
            "a video is cut only from an archive whose start is known"),
        "An archive of no number beside a list of no run: " + Said(OpenVideoSource(request).status()));
    // A directory is no archive's name, however it is written.
    request.archive = other.string() + "/";
    expect(
        Holds(
            OpenVideoSource(request).status(),
            absl::StatusCode::kInvalidArgument,
            "is not a file of the game directory"),
        "An archive named as the game directory: " + Said(OpenVideoSource(request).status()));
  }
  // A detected list is of the run its name says.
  {
    const fs::path game = NewGame();
    fs::copy_file(game / kArchive, game / "game-a-program_4k_output-with-audio-8.mp4");
    ShiftList list = Imported({{10000, 25000}}, "", 0);
    list.source = Source{};
    list.source.kind = "detected";
    list.source.database = "game-a_telemetry-8.db";
    list.source.run_id = "run-a";
    list.source.sample_count = 1801;
    list.clock.origin_ns = 171'000'000'000;
    list.clock.origin_source = "launch.start-time-ns";
    SaveList(game, list, "shifts-8");
    const auto source = OpenVideoSource(Request(game));
    expect(source.ok(), "A detected list: " + Said(source.status()));
    if (source.ok()) {
      same(source->archive_name, "game-a-program_4k_output-with-audio-8.mp4", "the archive of the list's run");
      expect(source->times.start_ms == 171000 && source->start_source == "launch.start-time-ns", "The run's origin");
    }
    VideoSourceRequest request = Request(game);
    request.run = 8;
    expect(OpenVideoSource(request).ok(), "The list of a run by the run's number");
    request.run = 9;
    expect(absl::IsNotFound(OpenVideoSource(request).status()), "A run without a list");
    // A detection whose run has no archive in the game directory: it has a run, though it names no archive.
    fs::remove(game / "game-a-program_4k_output-with-audio-8.mp4");
    same(
        Said(OpenVideoSource(Request(game)).status()),
        "NOT_FOUND: no archive of the run of the list shifts-8 is in the game directory: name the archive to cut "
        "from with --archive",
        "a detection whose run's archives are gone");
    fs::copy_file(game / kArchive, game / "game-a-program_4k_output-with-audio-8.mp4");
    // A detection that was paired with an archive of another number is still of the run its name says: that
    // run's other archives are its own.
    ArchiveRecord paired;
    paired.name = kArchive;
    list.source.archive = paired;
    SaveList(game, list, "shifts-8");
    fs::copy_file(game / kArchive, game / "game-a-stitched_output-with-audio-8.mp4");
    request = Request(game);
    request.route = "stitched";
    const auto stitched = OpenVideoSource(request);
    expect(stitched.ok(), "A detection paired with another number's archive: " + Said(stitched.status()));
    if (stitched.ok()) {
      same(stitched->archive_name, "game-a-stitched_output-with-audio-8.mp4", "the stitched archive of the list's run");
      expect(stitched->times.start_ms == 171000 && stitched->notes.empty(), "It begins where the run does");
    }
  }
  // An import against the archive of a run with a label: the run is the label and the number, and its other
  // archives are found by both.
  {
    const std::string labelled = "game-a-program_4k_output-with-audio--trial-3.mp4";
    const fs::path game = NewGame(Dense(), labelled);
    fs::copy_file(game / labelled, game / "game-a-stitched_output-with-audio--trial-3.mp4");
    fs::copy_file(game / labelled, game / "game-a-stitched_output-with-audio-3.mp4");
    SaveList(game, Imported({{10000, 25000}}, labelled, 300000));
    VideoSourceRequest request = Request(game);
    request.route = "stitched";
    const auto source = OpenVideoSource(request);
    expect(source.ok(), "A run with a label: " + Said(source.status()));
    if (source.ok()) {
      same(source->archive_name, "game-a-stitched_output-with-audio--trial-3.mp4", "the stitched archive of that run");
      same(source->route + " " + std::to_string(source->generation), "stitched 3", "its route and number");
    }
  }
  // The game's corrections: applied, and held to the list's clock.
  {
    const fs::path game = NewGame();
    ShiftList list = Imported({{10000, 25000}, {40000, 55000}});
    list.clock.left_offset_ns = 0;
    list.clock.right_offset_ns = 12'345'678;
    list.clock.frame_rate = std::pair<int64_t, int64_t>{60000, 1001};
    SaveList(game, list);
    WriteCorrections(game, {{"shift", 10000, 25000}});
    auto source = OpenVideoSource(Request(game));
    expect(source.ok(), "A game with corrections: " + Said(source.status()));
    if (source.ok()) {
      expect(
          source->corrections_revision == 1 &&
              source->corrections_sha256 == json::Sha256Hex(Slurp(CorrectionsPath(game))),
          "The corrections' revision and hash");
      expect(
          FindPlayer(source->effective, kPlayer)->shifts[0].state == ShiftState::kDropped,
          "The corrections are applied");
      expect(
          source->notes.size() == 1 && source->notes[0].find("is taken on trust") != std::string::npos,
          "Corrections that state no clock are taken on trust, and it is said");
    }
    // Corrections made on another clock are not applied: the list is refused.
    Save(
        game,
        kCorrectionsFileName,
        "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 2, \"clock\": {\"right_offset_ns\": 99345678}, "
        "\"statements\": []}\n");
    source = OpenVideoSource(Request(game));
    expect(
        Holds(source.status(), absl::StatusCode::kFailedPrecondition, "the list is on another clock") &&
            Holds(source.status(), absl::StatusCode::kFailedPrecondition, "87.000 ms apart"),
        "Corrections on another clock: " + Said(source.status()));
    Save(
        game,
        kCorrectionsFileName,
        "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 3, \"clock\": {\"right_offset_ns\": 12945678}, "
        "\"statements\": []}\n");
    source = OpenVideoSource(Request(game));
    expect(source.ok() && source->notes.empty(), "An offset within a frame is the same clock, and nothing is said");
    // Corrections this build cannot read stop the command: none is passed over.
    Save(game, kCorrectionsFileName, "{\"schema\": \"hstream-shift-corrections-v2\"}\n");
    expect(absl::IsInvalidArgument(OpenVideoSource(Request(game)).status()), "Corrections of another schema");
  }
  // An archive the cut does not take, and a list that is no list.
  {
    media::test::SyntheticMp4 reordered = Dense();
    reordered.composition_offsets = {1024, 0};
    const fs::path game = NewGame(reordered);
    SaveList(game, Imported({{10000, 25000}}));
    expect(
        absl::IsFailedPrecondition(OpenVideoSource(Request(game)).status()),
        "An archive whose index shows another order of its pictures: " + Said(OpenVideoSource(Request(game)).status()));
    Save(game, "imported-first.json", "{\"schema\": \"hstream-shifts-v9\"}\n");
    const auto refused = OpenVideoSource(Request(game));
    expect(
        absl::IsInvalidArgument(refused.status()) &&
            refused.status().message().find(ListPath(game, "imported-first").string() + ": ") == 0,
        "A list of another schema, by its file: " + Said(refused.status()));
  }
}

// ---- A player's plan --------------------------------------------------------------------------------------

void Plans() {
  // A chapter list holds 255 chapters: a video of 256 shifts has none and says so, and its sidecar still has
  // each shift.
  {
    const fs::path game = NewGame();
    std::vector<S> shifts;
    for (int i = 0; i < 256; ++i)
      shifts.push_back({i * 200, i * 200 + 100});
    SaveList(game, Imported(shifts));
    auto plan = PlanOf(game, Video(0, 0));
    expect(plan.ok(), "A plan of 256 shifts: " + Said(plan.status()));
    if (plan.ok()) {
      expect(plan->sidecar.clips.size() == 256, "The sidecar has each of them");
      expect(
          plan->notes ==
              std::vector<std::string>({"more than 255 shifts, so the video has no chapter list: its "
                                        "sidecar says where each shift is"}),
          "It is said that the video has no chapters");
    }
    shifts.pop_back();
    SaveList(game, Imported(shifts));
    plan = PlanOf(game, Video(0, 0));
    expect(plan.ok() && plan->sidecar.clips.size() == 255 && plan->notes.empty(), "255 shifts have their chapters");
    // And a video holds 4096 shifts: a player with one more, which only a person's statements can give him,
    // is refused by name.
    std::vector<Said17> statements;
    for (int i = 0; i < 4096; ++i)
      statements.push_back({"on", 2000 + i * 10, 2000 + i * 10 + 1});
    WriteCorrections(game, statements);
    SaveList(game, Imported({{1000, 1100}}));
    plan = PlanOf(game, Video(0, 0));
    same(
        Said(plan.status()),
        "FAILED_PRECONDITION: home:17 has more shifts than one video holds (4096)",
        "a player with 4097 shifts");
    statements.pop_back();
    WriteCorrections(game, statements, 2);
    plan = PlanOf(game, Video(0, 0));
    expect(plan.ok() && plan->sidecar.clips.size() == 4096, "4096 shifts are one video: " + Said(plan.status()));
  }
  // A video holds 4096 ranges too, and a player within his shifts can be past them: a stay lies in as many
  // ranges as long stoppages cut it into. Here one stay over 4096 stretches of play, each a range of its own
  // in an archive whose every picture is an IDR picture, and a second shift after it.
  {
    media::test::SyntheticMp4 shape = Dense();
    shape.pictures = 6200;
    shape.slice = [](uint32_t) { return 5; };
    const fs::path game = NewGame(shape);
    std::vector<Span> play;
    for (int i = 0; i < 4096; ++i)
      play.push_back({i * 50, i * 50 + 20});
    VideoSettings settings = Video(0, 0);
    settings.maximum_stoppage_ms = 0;
    ShiftList list = Imported({{0, 204790}, {204900, 204950}});
    list.play = play;
    list.play_source = "made-up";
    SaveList(game, list);
    auto plan = PlanOf(game, settings);
    same(
        Said(plan.status()),
        "FAILED_PRECONDITION: the shifts of home:17 are cut in more ranges than one video holds (4096)",
        "two shifts in 4097 ranges");
    list = Imported({{0, 204790}});
    list.play = play;
    list.play_source = "made-up";
    SaveList(game, list);
    plan = PlanOf(game, settings);
    expect(
        plan.ok() && plan->sidecar.ranges.size() == 4096 && plan->sidecar.clips.size() == 1 &&
            plan->clips.clips[0].pieces.size() == 4096,
        "4096 ranges are one video: " + Said(plan.status()));
  }
  // An archive without a picture is none to cut from.
  {
    media::test::SyntheticMp4 shape = Dense();
    shape.pictures = 0;
    const fs::path game = NewGame(shape);
    SaveList(game, Imported({{1000, 1100}}));
    expect(
        Holds(
            OpenVideoSource(Request(game)).status(), absl::StatusCode::kDataLoss, "has a video track without pictures"),
        "An archive without a picture: " + Said(OpenVideoSource(Request(game)).status()));
  }
  // An archive with an IDR picture every third of a second: a range begins where it was asked to.
  {
    const fs::path game = NewGame();
    SaveList(
        game,
        Imported({{10000, 25000}, {40000, 55000, 0.4}, {56000, 58000, 0.9, true}, {58500, 70000}}, kArchive, 300000));
    const auto plan = PlanOf(game);
    expect(plan.ok(), "A plan: " + Said(plan.status()));
    if (plan.ok()) {
      // The first shift from its lead-in to its tail; the last is cut off where the archive ends.
      same(Ranges(plan->sidecar), "307000-330000@0 355333-360000@23000", "the ranges as they are copied");
      same(Clips(plan->sidecar), "1@0/0 4@23167/1", "the clips, where their pictures land");
      expect(plan->sidecar.duration_ms == 27667, "The video's length");
      expect(
          plan->clips.shifts == 4 && plan->clips.not_taken == 2 && plan->unstartable == 0, "Two shifts are left out");
      same(plan->prefix, "game-a-shifts-home-17-program_4k-3", "the video's name before its version");
      same(plan->next_name, "game-a-shifts-home-17-program_4k-3-v1.mp4", "the name it would get");
      expect(plan->current.empty() && plan->nothing.empty() && plan->notes.empty(), "Nothing is current yet");
      const VideoSidecar& sidecar = plan->sidecar;
      expect(
          sidecar.side == "home" && sidecar.number == "17" && sidecar.form == "copy" && sidecar.created_utc.empty() &&
              sidecar.archive_name == kArchive && sidecar.archive_frames == 1800 &&
              sidecar.archive_size == static_cast<int64_t>(fs::file_size(game / kArchive)) &&
              sidecar.archive_start_time_ms == 300000 && sidecar.list_name == "imported-first.json" &&
              sidecar.list_sha256 == json::Sha256Hex(Slurp(ListPath(game, "imported-first"))) &&
              sidecar.corrections_revision == 0 && sidecar.plan_sha256 == plan->sha256,
          "The sidecar says what the video was cut from");
      same(sidecar.clips[0].id + " " + sidecar.clips[1].id, "shift:home:17:310 shift:home:17:358", "the clips' ids");
      same(sidecar.clips[0].title + "|" + sidecar.clips[1].title, "Shift 1 of 4|Shift 4 of 4", "the titles");
      expect(
          plan->sha256 == PlanSha256(kArchive, sidecar.archive_size, 300000, plan->asked, plan->clips.clips),
          "The plan's hash is of the archive, the ranges asked and the clips");
      expect(
          plan->asked.size() == 2 && plan->asked[0].start_ms == 307000 && plan->asked[0].end_ms == 330000 &&
              plan->asked[1].start_ms == 355500 && plan->asked[1].end_ms == 360000,
          "The ranges asked of the cut");
      expect(plan->splice.bytes > 0 && plan->splice.chapters.size() == 2, "The cut is planned, with a chapter a shift");
      same(plan->splice.chapters[1].title, "Shift 4 of 4", "a chapter's title");
    }
    // A review file: the shifts left out, under a name of its own, with titles that say where to look.
    const auto review = PlanOf(game, Video(), Inclusion::kUncertain);
    expect(review.ok(), "A review file: " + Said(review.status()));
    if (review.ok()) {
      same(review->prefix, "game-a-shifts-home-17-program_4k-3-review", "a review file's name");
      same(review->sidecar.form, "review", "its form");
      // The two shifts a player's video leaves out; their clips overlap, so they are one range.
      same(Ranges(review->sidecar), "337000-360000@0", "a review file's one range");
      same(Clips(review->sidecar), "2@0/0 3@16000/0", "its two shifts");
      same(review->sidecar.clips[0].title, "Shift 2 of 4 \xC2\xB7 00:00:37 \xC2\xB7 0.40", "a review file's title");
    }
    const auto all = PlanOf(game, Video(), Inclusion::kAll);
    expect(all.ok() && all->prefix == plan->prefix && all->sha256 != plan->sha256, "Another plan under the same name");
    // A player the list does not hold, and one with nothing to cut.
    const auto source = OpenVideoSource(Request(game));
    expect(
        Holds(
            PlanPlayerVideo(*source, {"home", "71"}, Video(), Inclusion::kCertain).status(),
            absl::StatusCode::kNotFound,
            "the list imported-first holds no player home:71"),
        "A player the list does not hold");
  }
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000, 0.4}, {30000, 40000, 0.9, true}, {50000, 55000}, {70000, 80000}}));
    WriteCorrections(game, {{"shift", 50000, 55000}});
    const auto plan = PlanOf(game);
    expect(plan.ok() && plan->clips.clips.empty(), "A player with nothing to cut has a plan that holds nothing");
    if (plan.ok()) {
      same(
          plan->nothing,
          "home:17 has no shift to cut: of 4 shifts, 2 left out as uncertain, which --include-uncertain takes, 1 "
          "dropped, 1 outside the archive",
          "why nothing is cut");
      const auto source = OpenVideoSource(Request(game));
      expect(
          Holds(
              ExportPlayerVideo(*source, *plan, How()).status(),
              absl::StatusCode::kInvalidArgument,
              "holds nothing to cut"),
          "Such a plan is not exported");
    }
    const auto review = PlanOf(game, Video(), Inclusion::kUncertain);
    expect(review.ok() && review->clips.clips.size() == 2, "A review file of the two uncertain shifts");
    // A player's video of somebody without an uncertain shift has no review file.
    SaveList(game, Imported({{10000, 25000}}));
    fs::remove(CorrectionsPath(game));
    const auto none = PlanOf(game, Video(), Inclusion::kUncertain);
    expect(none.ok(), "A review file of nothing: " + Said(none.status()));
    if (none.ok())
      same(
          none->nothing,
          "home:17 has no shift to cut: of 1 shift, 1 not for review, which a review file leaves out",
          "why a review file holds nothing");
    SaveList(game, Imported({}));
    const auto empty = PlanOf(game);
    expect(empty.ok() && empty->nothing == "home:17 has no shift", "A player without a shift");
  }
  // The names of other archives and other players.
  {
    const fs::path labelled = NewGame(Dense(), "game-a-program_4k_output-with-audio--frame135-8.mp4");
    SaveList(labelled, Imported({{10000, 25000}}, "game-a-program_4k_output-with-audio--frame135-8.mp4"));
    same(PlanOf(labelled)->prefix, "game-a-shifts-home-17-program_4k-8", "an archive with a label");
    const fs::path unnumbered = NewGame(Dense(), "game-a-stitched_output-with-audio.mp4");
    SaveList(unnumbered, Imported({{10000, 25000}}, "game-a-stitched_output-with-audio.mp4"));
    same(PlanOf(unnumbered)->prefix, "game-a-shifts-home-17-stitched", "an archive without a number");
    const fs::path odd = NewGame(Dense(), "a recording.mp4", "Game (B) 2026-12-01");
    SaveList(odd, Imported({{10000, 25000}}, "a recording.mp4"));
    same(PlanOf(odd)->prefix, "Game_B_2026-12-01-shifts-home-17-archive", "a directory's name cleaned");
    const fs::path nameless = NewGame(Dense(), kArchive, "...");
    SaveList(nameless, Imported({{10000, 25000}}));
    same(
        Said(PlanOf(nameless).status()),
        "INVALID_ARGUMENT: the name of the game directory gives a video no name: it holds no letter and no digit",
        "a directory whose name holds no letter and no digit");
    // A game named through `.`: the directory's own name is found.
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}));
    VideoSourceRequest request = Request(game / ".");
    const auto source = OpenVideoSource(request);
    expect(source.ok(), "A game named with a point at its end: " + Said(source.status()));
    if (source.ok())
      same(
          PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain)->prefix,
          "game-a-shifts-home-17-program_4k-3",
          "the directory's own name");
    // A slash at its end is the same directory.
    const auto slashed = OpenVideoSource(Request(game.string() + "/"));
    expect(
        slashed.ok() &&
            PlanPlayerVideo(*slashed, kPlayer, Video(), Inclusion::kCertain)->prefix ==
                "game-a-shifts-home-17-program_4k-3",
        "A game named with a slash at its end");
    // A game reached under another name is named as the command named it, not as where the name leads.
    const fs::path alias = game.parent_path() / "alias";
    fs::create_directory_symlink(game, alias);
    const auto linked = OpenVideoSource(Request(alias));
    expect(linked.ok(), "A game reached through a link: " + Said(linked.status()));
    if (linked.ok())
      same(
          PlanPlayerVideo(*linked, kPlayer, Video(), Inclusion::kCertain)->prefix,
          "alias-shifts-home-17-program_4k-3",
          "the name the game was given under");
    ShiftList other = Imported({{10000, 25000}});
    other.players[0].number = "07";
    other.players.push_back(other.players[0]);
    other.players[1].side = "away";
    other.players[1].number = "u1";
    SaveList(game, other);
    const auto renamed = OpenVideoSource(Request(game));
    same(
        PlanPlayerVideo(*renamed, {"home", "07"}, Video(), Inclusion::kCertain)->prefix,
        "game-a-shifts-home-07-program_4k-3",
        "a number with a zero before it");
    same(
        PlanPlayerVideo(*renamed, {"away", "u1"}, Video(), Inclusion::kCertain)->prefix,
        "game-a-shifts-away-u1-program_4k-3",
        "a sweater without a number");
  }
}

// Ranges fitted to the pictures a cut can begin on, in an archive with an IDR picture every three seconds.
void Fitted() {
  const VideoSettings bare = Video(0, 0);
  // A range begins on the IDR picture before it, and its clip where it was asked to.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{10000, 20000}}));
    const auto plan = PlanOf(game, bare);
    expect(plan.ok(), "A plan in an archive with few IDR pictures: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "9000-20000@0", "a range from the IDR picture before its start");
      same(Clips(plan->sidecar), "1@1000/0", "the clip lands after the cut's own lead-in");
      expect(plan->asked[0].start_ms == 10000, "What was asked stays what was asked");
    }
  }
  // A range whose cut would begin inside the range before it is one range with it: nothing is shown twice.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{5000, 8000}, {8500, 12000}, {20000, 22000}}));
    const auto plan = PlanOf(game, bare);
    expect(plan.ok(), "Two ranges half a second apart: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "3000-12000@0 18000-22000@9000", "the second begins in the first: one range");
      same(Clips(plan->sidecar), "1@2000/0 2@5500/0 3@11000/1", "each clip where its picture lands");
      expect(
          plan->asked.size() == 2 && plan->asked[0].start_ms == 5000 && plan->asked[0].end_ms == 12000,
          "One range is asked of the cut");
    }
    // A cut that begins exactly where the range before ends is one range with it too.
    SaveList(game, Imported({{5000, 9000}, {10000, 12000}}));
    const auto touching = PlanOf(game, bare);
    expect(
        touching.ok() && Ranges(touching->sidecar) == "3000-12000@0", "A cut that begins where the range before ends");
    // And one that begins a picture later stays its own.
    SaveList(game, Imported({{5000, 8900}, {10000, 12000}}));
    const auto apart = PlanOf(game, bare);
    expect(
        apart.ok() && Ranges(apart->sidecar) == "3000-8900@0 9000-12000@5900",
        "A cut that begins after the range before: " + (apart.ok() ? Ranges(apart->sidecar) : Said(apart.status())));
  }
  // An archive that is cut after any picture ends a range where the off-time begins, not on a group's edge.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{1000, 20000}}));
    WriteCorrections(game, {{"span", 8200, 10000}});
    const auto plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-8200@0 12000-20000@8200",
        "Off-time between two key pictures: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
  }
  // No video shows time a person removed: where the IDR picture before a range lies in the player's off-time,
  // the range begins on the first one after it.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{1000, 20000}}));
    WriteCorrections(game, {{"span", 8000, 10000}});
    auto plan = PlanOf(game, bare);
    expect(plan.ok(), "An off inside a stay: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "0-8000@0 12000-20000@8000", "the second range begins after the off-time");
      same(Clips(plan->sidecar), "1@1000/0 2@8001/1", "its clip begins with it");
      expect(plan->asked[1].start_ms == 12001 && plan->unstartable == 0, "It is asked from the picture's own time");
      expect(plan->sidecar.corrections_revision == 1, "The sidecar says which corrections were applied");
    }
    // An IDR picture exactly where the off-time ends is one to begin on.
    WriteCorrections(game, {{"span", 8000, 9000}}, 2);
    plan = PlanOf(game, bare);
    expect(plan.ok() && Ranges(plan->sidecar) == "0-8000@0 9000-20000@8000", "An IDR picture where the off-time ends");
    // A millisecond later it is not: the picture began in the off-time.
    WriteCorrections(game, {{"span", 8000, 9001}}, 3);
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-8000@0 12000-20000@8000",
        "An IDR picture a millisecond inside the off-time: " +
            (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // With a lead-in the planned start is the off-time's edge, and the cut may not go back before it either.
    WriteCorrections(game, {{"span", 8000, 10000}}, 4);
    plan = PlanOf(game, Video(3000, 5000));
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-8000@0 12000-25000@8000",
        "With a lead-in and a tail: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // Off-time that lies farther back than the cut reaches changes nothing.
    SaveList(game, Imported({{1000, 2000}, {13000, 20000}}));
    WriteCorrections(game, {{"shift", 1000, 2000}}, 5);
    plan = PlanOf(game, bare);
    expect(plan.ok() && Ranges(plan->sidecar) == "12000-20000@0", "Off-time before the IDR picture a range begins on");
  }
  // A range that is moved past the off-time begins after the range before it, though the picture its cut
  // would have begun on lies in that range: the two stay two, with the off-time between them.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{4000, 7000}, {8000, 20000}}));
    WriteCorrections(game, {{"span", 7000, 8000}});
    const auto plan = PlanOf(game, bare);
    expect(plan.ok(), "Off-time between two ranges that share an IDR picture: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "3000-7000@0 9000-20000@4000", "the second range is its own, moved");
      same(Clips(plan->sidecar), "1@1000/0 2@4001/1", "its clip begins with it");
    }
  }
  // A range that holds no IDR picture after the off-time cannot be cut, and is left out.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{4000, 8000}, {30000, 40000}}));
    // A second and a half that a person added right after time he removed: the next IDR picture is past it.
    WriteCorrections(game, {{"span", 8000, 10000}, {"on", 10000, 11500}});
    auto plan = PlanOf(game, bare);
    expect(plan.ok(), "A range without a picture to begin on: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "3000-8000@0 30000-40000@5000", "it is left out");
      same(Clips(plan->sidecar), "1@1000/0 3@5000/1", "and so is its shift");
      expect(plan->unstartable == 1 && plan->clips.clips.size() == 2, "It is counted");
    }
    // Two shifts in one range, the first of them over before the first picture the range can begin on: that
    // shift is left out and counted, and the other is cut from that picture and is shorter by what it lost.
    VideoSettings joining = bare;
    joining.merge_gap_ms = 30000;
    SaveList(game, Imported({{11500, 20000}}));
    WriteCorrections(game, {{"span", 8000, 10000}, {"on", 10000, 11000}}, 2);
    plan = PlanOf(game, joining);
    expect(plan.ok(), "A range whose first shift ends before a picture to begin on: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "12000-20000@0", "the range begins on the IDR picture after the off-time");
      same(Clips(plan->sidecar), "2@1/0", "the shift that has no picture of its own in it has no clip");
      expect(plan->unstartable == 1 && plan->clips.shifts == 2, "It is counted as a shift that cannot be cut");
      expect(
          plan->clips.clips.size() == 1 && plan->clips.clips[0].start_ms == 12001 &&
              plan->clips.clips[0].length_ms == 7999,
          "The other shift is as long as what is left of it");
    }
    // A first shift that still has a picture in the range keeps its clip, from where the range begins.
    WriteCorrections(game, {{"span", 8000, 10000}, {"on", 10000, 12100}}, 3);
    SaveList(game, Imported({{12600, 20000}}));
    plan = PlanOf(game, joining);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "12000-20000@0" && Clips(plan->sidecar) == "1@1/0 2@600/0" &&
            plan->unstartable == 0 && plan->clips.clips[0].length_ms == 99,
        "A first shift with a tenth of a second left: " + (plan.ok() ? Clips(plan->sidecar) : Said(plan.status())));
    // Where that leaves nothing, the plan says why.
    SaveList(game, Imported({{10000, 11500}}));
    WriteCorrections(game, {{"span", 9000, 10000}}, 4);
    plan = PlanOf(game, bare);
    expect(plan.ok() && plan->clips.clips.empty(), "A player whose one range cannot be cut");
    if (plan.ok())
      same(
          plan->nothing,
          "home:17 has no shift to cut: of 1 shift, 1 with no picture in the archive that a cut can begin on",
          "why nothing is cut");
  }
  // A stay over a long stoppage whose two pieces can both be begun: a stay of 10 to 52 s over play from 0 to
  // 20 s and from 40 to 60 s, where a stoppage of 10 s is allowed. Each piece is a range, 18 s and 20 s long,
  // and the stay is one clip: it begins with the first piece, in that piece's range, and is as long as the two
  // pieces together. Its chapter stands where it begins, and the sidecar keeps its rules. Once in an archive
  // whose ranges begin where they are asked to, and once where each begins a second early.
  for (const bool early : {false, true}) {
    const fs::path game = NewGame(early ? Sparse() : Dense());
    ShiftList list = Imported({{10000, 52000}});
    list.play = std::vector<Span>{{0, 20000}, {40000, 60000}};
    list.play_source = "made-up";
    SaveList(game, list);
    VideoSettings settings = Video();
    settings.maximum_stoppage_ms = 10000;
    const auto plan = PlanOf(game, settings);
    const std::string where = early ? ", ranges a second early" : "";
    expect(plan.ok(), "A stay over a long stoppage, both pieces cut" + where + ": " + Said(plan.status()));
    if (!plan.ok())
      continue;
    same(
        Ranges(plan->sidecar),
        early ? "6000-25000@0 36000-57000@19000" : "7000-25000@0 37000-57000@18000",
        "a range a piece" + where);
    same(
        Clips(plan->sidecar),
        early ? "1@1000/0" : "1@0/0",
        "the clip begins with the first piece, in its range" + where);
    expect(plan->unstartable == 0 && plan->clips.clips.size() == 1, "The stay is one clip" + where);
    if (plan->clips.clips.size() != 1)
      continue;
    const Clip& clip = plan->clips.clips[0];
    expect(clip.start_ms == 7000 && clip.range == 0, "The clip begins where its first piece does" + where);
    expect(
        clip.length_ms == 38000,
        "The clip is as long as its two pieces together" + where + ": " + std::to_string(clip.length_ms));
    expect(
        clip.pieces.size() == 2 && clip.pieces[0].start_ms == 7000 && clip.pieces[0].end_ms == 25000 &&
            clip.pieces[1].start_ms == 37000 && clip.pieces[1].end_ms == 57000,
        "Its pieces are the two that were cut" + where);
    expect(
        plan->splice.chapters.size() == 1 && plan->splice.chapters[0].at_ns == (early ? 1'000'000'000 : 0),
        "Its chapter stands where it begins in the video" + where);
    expect(
        GameTimeAt(plan->sidecar, plan->sidecar.clips[0].at_ms) == 7000,
        "The clip's place in the video is the game time it begins at" + where);
    VideoSidecar stamped = plan->sidecar;
    stamped.created_utc = kStamp;
    same(Said(ValidateVideoSidecar(stamped)), "OK", "the sidecar of a clip whose pieces lie in two ranges" + where);
  }
  // A stay that a long stoppage cuts in two pieces, which lie in two ranges, with the baseline's lead-in, tail
  // and longest stoppage, in an archive with an IDR picture every eight seconds. Its first piece, six seconds
  // right after time a person removed, holds no picture to begin on and goes. The shift is in the video all the
  // same, with its second piece: its clip begins there, and it is not counted as one that cannot be cut.
  {
    media::test::SyntheticMp4 shape = Dense();
    shape.pictures = 6000;
    shape.slice = [](uint32_t picture) { return picture % 240 == 0 ? 5 : 1; };
    VideoSettings joining = Video();
    joining.merge_gap_ms = 30000;
    const std::vector<Span> play = {{0, 25500}, {90000, 200000}};
    const fs::path game = NewGame(shape);
    ShiftList list = Imported({{24500, 170000}, {180000, 190000}});
    list.play = play;
    list.play_source = "made-up";
    SaveList(game, list);
    WriteCorrections(game, {{"span", 10000, 24500}});
    auto plan = PlanOf(game, joining);
    expect(plan.ok(), "A stay in two pieces whose first cannot be begun: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "80000-195000@0", "the range of its second piece, with the shift after it");
      same(Clips(plan->sidecar), "1@7000/0 2@97000/0", "the stay's clip begins with its second piece");
      expect(plan->unstartable == 0 && plan->clips.shifts == 2, "No shift is counted as left out");
      expect(
          plan->clips.clips.size() == 2 && plan->clips.clips[0].start_ms == 87000 &&
              plan->clips.clips[0].length_ms == 88000 && plan->clips.clips[0].pieces.size() == 1,
          "The clip is as long as the piece that is left");
    }
    // The stay alone is a video of that piece, where it was a player with nothing to cut.
    const fs::path alone = NewGame(shape);
    list = Imported({{24500, 170000, 0.4}});
    list.play = play;
    list.play_source = "made-up";
    SaveList(alone, list);
    WriteCorrections(alone, {{"span", 10000, 24500}});
    plan = PlanOf(alone, joining, Inclusion::kAll);
    expect(
        plan.ok() && plan->nothing.empty() && Ranges(plan->sidecar) == "80000-175000@0" &&
            Clips(plan->sidecar) == "1@7000/0" && plan->unstartable == 0,
        "The stay alone: " + (plan.ok() ? Ranges(plan->sidecar) + " " + plan->nothing : Said(plan.status())));
    // A review file's title says where the clip begins in the archive: with the piece that is left.
    plan = PlanOf(alone, joining, Inclusion::kUncertain);
    expect(plan.ok() && plan->clips.clips.size() == 1, "A review file of that stay: " + Said(plan.status()));
    if (plan.ok() && plan->clips.clips.size() == 1) {
      same(
          plan->sidecar.clips[0].title,
          "Shift 1 of 1 \xC2\xB7 00:01:27 \xC2\xB7 0.40",
          "the title of a clip that moved");
      same(plan->splice.chapters[0].title, plan->sidecar.clips[0].title, "its chapter's title");
    }
  }
  // Such a stay that shares its first range with another shift. The range is moved past the stay's first piece
  // and still holds the other shift: the stay's clip is not placed there, where none of its pictures is, but
  // with its second piece, in the range after.
  {
    const fs::path game = NewGame();
    ShiftList list = Imported({{10050, 40000}, {10250, 12000}});
    list.play = std::vector<Span>{{0, 10250}, {30000, 60000}};
    list.play_source = "made-up";
    SaveList(game, list);
    WriteCorrections(game, {{"span", 5000, 10050}});
    VideoSettings settings = bare;
    settings.maximum_stoppage_ms = 10000;
    const auto plan = PlanOf(game, settings);
    expect(plan.ok(), "A stay in two pieces beside another shift: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "10333-12000@0 30000-40000@1667", "the first range begins after the off-time");
      same(Clips(plan->sidecar), "1@1667/1 2@1/0", "each clip where a picture of its own lands");
      expect(
          plan->unstartable == 0 && plan->clips.clips[0].start_ms == 30000 && plan->clips.clips[0].length_ms == 10000,
          "The stay is shown from its second piece, for as long as that is");
    }
  }
  // After off-time a range is moved to an IDR picture among the 32 key pictures that follow, and no further:
  // an archive with a key picture every second and its next IDR picture 32 seconds on, or 33.
  for (const uint32_t second : {32u, 33u}) {
    media::test::SyntheticMp4 shape = Dense();
    shape.hevc = true;
    shape.slice = [second](uint32_t picture) {
      return picture == 0 || picture == second * 30 ? 20 : picture % 30 == 0 ? 21 : 1;
    };
    const fs::path game = NewGame(shape);
    SaveList(game, Imported({{600, 50000}}));
    WriteCorrections(game, {{"span", 0, 600}});
    const auto plan = PlanOf(game, bare);
    expect(plan.ok(), "An archive whose next IDR picture is far: " + Said(plan.status()));
    if (plan.ok() && second == 32)
      expect(
          Ranges(plan->sidecar) == "32000-50000@0" && plan->unstartable == 0,
          "The 32nd key picture is still asked: " + Ranges(plan->sidecar));
    if (plan.ok() && second == 33)
      same(
          plan->nothing,
          "home:17 has no shift to cut: of 1 shift, 1 with no picture in the archive that a cut can begin on",
          "the 33rd key picture is not asked any more");
  }
  // An archive whose first key picture is no IDR picture: a range before its first IDR picture begins on that
  // one where it holds it, and is left out where it does not. Nothing is refused for it.
  {
    media::test::SyntheticMp4 shape = Dense();
    shape.hevc = true;
    shape.slice = [](uint32_t picture) {
      return picture == 0 ? 21 : picture % 90 == 0 ? 20 : picture % 30 == 0 ? 21 : 1;
    };
    const fs::path game = NewGame(shape);
    SaveList(game, Imported({{1000, 10000}}));
    auto plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "3000-10000@0" && Clips(plan->sidecar) == "1@1/0" &&
            plan->unstartable == 0,
        "A range that holds the archive's first IDR picture: " +
            (plan.ok() ? Ranges(plan->sidecar) + " " + Clips(plan->sidecar) : Said(plan.status())));
    SaveList(game, Imported({{1000, 2000}, {20000, 30000}}));
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "18000-30000@0" && Clips(plan->sidecar) == "2@2000/0" &&
            plan->unstartable == 1,
        "A range before the archive's first IDR picture: " +
            (plan.ok() ? Ranges(plan->sidecar) + " " + Clips(plan->sidecar) : Said(plan.status())));
  }
  // An archive that changed after it was opened: the plan says so and is none.
  {
    const fs::path game = NewGame(Sparse());
    SaveList(game, Imported({{10000, 20000}}));
    const auto source = OpenVideoSource(Request(game));
    expect(source.ok(), "A source to change: " + Said(source.status()));
    std::ofstream(game / kArchive, std::ios::binary | std::ios::app) << "more";
    if (source.ok()) {
      const auto plan = PlanPlayerVideo(*source, kPlayer, bare, Inclusion::kCertain);
      expect(
          Holds(plan.status(), absl::StatusCode::kAborted, "changed since its index was read"),
          "An archive that grew under the plan: " + Said(plan.status()));
    }
  }
  // An archive with one IDR picture, its first: every range begins there, so all of them are one.
  {
    media::test::SyntheticMp4 shape = Dense();
    shape.hevc = true;
    const fs::path game = NewGame(shape);
    SaveList(game, Imported({{10000, 12000}, {30000, 32000}}));
    const auto plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-32000@0" && Clips(plan->sidecar) == "1@10000/0 2@30000/0",
        "An archive whose only IDR picture is its first: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // With off-time before a range no later picture can begin it.
    WriteCorrections(game, {{"span", 20000, 25000}});
    const auto off = PlanOf(game, bare);
    expect(
        off.ok() && Ranges(off->sidecar) == "0-12000@0" && off->unstartable == 1, "And off-time ends what it can show");
  }
  // A master cut in whole groups of pictures ends a range with the group before the player's off-time.
  {
    const fs::path game = NewGame(Reordering());
    SaveList(game, Imported({{2000, 9000}}));
    auto plan = PlanOf(game, bare);
    expect(plan.ok(), "A master of an older pipeline: " + Said(plan.status()));
    if (plan.ok()) {
      same(Ranges(plan->sidecar), "2000-9000@0", "a range that ends on a group's edge");
      expect(
          plan->notes ==
              std::vector<std::string>({"the archive may show its pictures in another order than it stores them, so "
                                        "each range ends with a whole group of pictures"}),
          "It is said that ranges end with whole groups");
    }
    SaveList(game, Imported({{2000, 5200}}));
    plan = PlanOf(game, bare);
    expect(plan.ok() && Ranges(plan->sidecar) == "2000-5500@0", "A range that ends inside a group runs on to its end");
    // Off-time from 9.2 s on: the group that holds 9.2 s would show 0.3 s of it.
    SaveList(game, Imported({{0, 20000}}));
    WriteCorrections(game, {{"span", 9200, 11000}});
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-9000@0 11000-20000@9000",
        "A range ends with the group before the off-time: " +
            (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // Off-time that lies past the group a range ends in changes nothing: the range ends with that group.
    SaveList(game, Imported({{0, 9200}}));
    WriteCorrections(game, {{"span", 11000, 12000}}, 5);
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-9500@0" && plan->asked[0].end_ms == 9200,
        "Off-time after the group a range ends in: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // A range that ends in the archive's last group, with off-time before that group's end: the group goes.
    SaveList(game, Imported({{50000, 59800}}));
    WriteCorrections(game, {{"span", 59900, 60000}}, 6);
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "50000-59500@0" && plan->asked[0].end_ms == 59500,
        "Off-time in the archive's last group: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // Two shifts in one range, the second of them in the group that goes: it has no picture left and no clip.
    VideoSettings joining = bare;
    joining.merge_gap_ms = 30000;
    SaveList(game, Imported({{2000, 9050}, {9100, 9180}}));
    WriteCorrections(game, {{"span", 9200, 11000}}, 7);
    plan = PlanOf(game, joining);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "2000-9000@0" && Clips(plan->sidecar) == "1@0/0" &&
            plan->unstartable == 1 && plan->clips.shifts == 2,
        "A shift in the group that goes: " +
            (plan.ok() ? Ranges(plan->sidecar) + " " + Clips(plan->sidecar) : Said(plan.status())));
    SaveList(game, Imported({{0, 20000}}));
    // Off-time that begins on a group's edge costs nothing.
    WriteCorrections(game, {{"span", 9500, 11000}}, 2);
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "0-9500@0 11000-20000@9500",
        "Off-time on a group's edge: " + (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // A range shorter than a group before the off-time holds no whole group: it is left out.
    SaveList(game, Imported({{5100, 5400}, {20000, 30000}}));
    WriteCorrections(game, {{"span", 5400, 7000}}, 3);
    plan = PlanOf(game, bare);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "20000-30000@0" && plan->unstartable == 1,
        "A range with no whole group before the off-time: " +
            (plan.ok() ? Ranges(plan->sidecar) : Said(plan.status())));
    // Two shifts joined into one range, with off-time before the first and after the second. The range begins
    // on the IDR picture after the first shift and ends with the group before the second: what is left of it
    // is the time between two shifts that are both left out, and it is not cut.
    SaveList(game, Imported({{6700, 6900}, {20000, 30000}}));
    WriteCorrections(game, {{"span", 4000, 5100}, {"on", 5100, 5200}, {"span", 6900, 8000}}, 8);
    plan = PlanOf(game, joining);
    expect(
        plan.ok() && Ranges(plan->sidecar) == "20000-30000@0" && Clips(plan->sidecar) == "3@0/0" &&
            plan->unstartable == 2 && plan->clips.shifts == 3,
        "A range that is left with nothing of a shift: " +
            (plan.ok() ? Ranges(plan->sidecar) + " " + Clips(plan->sidecar) : Said(plan.status())));
  }
}

// The rule a plan's cut is held to before it is taken: nothing of the off-time beside a range.
void OffTime() {
  const auto second = [](double seconds) { return static_cast<int64_t>(seconds * 1'000'000'000); };
  ClipRange free{10000, 20000, std::nullopt, std::nullopt};
  expect(KeepsOffTime({free}, {{second(5), second(25)}}, true, 0), "A range without off-time beside it");
  expect(KeepsOffTime({}, {}, true, 0), "No range");
  ClipRange after{10000, 20000, 10000, std::nullopt};
  expect(KeepsOffTime({after}, {{second(10), second(20)}}, false, 0), "A cut that begins where the off-time ends");
  expect(!KeepsOffTime({after}, {{second(10) - 1, second(20)}}, false, 0), "One that begins a nanosecond before");
  expect(KeepsOffTime({after}, {{second(10) + 1, second(99)}}, true, 0), "No off-time after it: it may end anywhere");
  ClipRange before{10000, 20000, std::nullopt, 20000};
  expect(KeepsOffTime({before}, {{second(1), second(20)}}, true, 0), "Whole groups that end where the off-time begins");
  expect(!KeepsOffTime({before}, {{second(1), second(20) + 1}}, true, 0), "Whole groups that run a nanosecond on");
  expect(
      KeepsOffTime({before}, {{second(1), second(20) + 1}}, false, 0),
      "A cut after any picture ends with a picture that began before the off-time");
  // Every range is asked, and the archive's start is taken off the game time.
  expect(
      !KeepsOffTime({free, after}, {{second(5), second(25)}, {second(9), second(20)}}, false, 0), "The second range");
  expect(!KeepsOffTime({after, free}, {{second(9), second(20)}, {second(5), second(25)}}, false, 0), "The first range");
  ClipRange late{310000, 320000, 310000, 320000};
  expect(KeepsOffTime({late}, {{second(10), second(20)}}, true, 300000), "An archive that begins five minutes in");
  expect(!KeepsOffTime({late}, {{second(9.999), second(20)}}, true, 300000), "Its start, a millisecond early");
  expect(!KeepsOffTime({late}, {{second(10), second(20.001)}}, true, 300000), "Its end, a millisecond late");
}

// ---- Staging and publication ---------------------------------------------------------------------------------

// The bytes a cut of a plan has, written straight to a file.
std::string CutOf(const VideoSource& source, const PlayerVideoPlan& plan) {
  const fs::path file = Scratch() / "cut.mp4";
  const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  const absl::Status cut = media::SpliceMp4(source.archive_path, source.index, plan.splice, fd, {});
  ::close(fd);
  expect(cut.ok(), "The cut is written: " + Said(cut));
  return Slurp(file);
}

void Exports() {
  const fs::path game = NewGame();
  SaveList(game, Imported({{10000, 25000}, {40000, 55000, 0.4}}, kArchive, 300000));
  const fs::path videos = game / "shifts";
  const std::string name = "game-a-shifts-home-17-program_4k-3";
  auto source = OpenVideoSource(Request(game));
  auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(source.ok() && plan.ok(), "A game to export from");

  // A first export: the video and its sidecar under GAME/shifts, version 1, and nothing else new in the game.
  std::vector<std::pair<uint64_t, uint64_t>> progress;
  std::string staged;
  VideoExport how = How();
  how.progress = [&](uint64_t done, uint64_t total) {
    progress.emplace_back(done, total);
    // While it is cut the video stands under work/, in a directory of the export's own, and GAME/shifts is empty.
    if (staged.empty())
      staged = Tree(game / "_hockeymon" / "shifts" / "work") + "|" + Tree(videos);
  };
  // The export says when the copy begins and when the publication does. The copy begins with a staged file
  // that is there and empty, before any byte is told; the publication when the last byte has been told, with
  // the whole video staged and GAME/shifts still empty.
  std::vector<VideoStage> stages;
  std::string at_copy, at_publish;
  const auto staged_bytes = [&] {
    uintmax_t bytes = 0;
    size_t files = 0;
    for (const auto& entry : fs::recursive_directory_iterator(game / "_hockeymon" / "shifts" / "work"))
      if (entry.is_regular_file()) {
        bytes += entry.file_size();
        ++files;
      }
    return std::to_string(files) + " file of " + std::to_string(bytes) + " bytes";
  };
  how.stage = [&](VideoStage stage) {
    stages.push_back(stage);
    const std::string seen =
        staged_bytes() + ", " + std::to_string(progress.size()) + " told, shifts [" + Tree(videos) + "]";
    (stage == VideoStage::kCopy ? at_copy : at_publish) = seen;
  };
  const size_t open_before = OpenDescriptors();
  auto exported = ExportPlayerVideo(*source, *plan, how);
  expect(exported.ok(), "A video is exported: " + Said(exported.status()));
  if (!exported.ok())
    return;
  expect(OpenDescriptors() == open_before, "An export leaves no descriptor of its own open");
  same(Told(stages), "copy publish", "the steps of an export that is written");
  same(at_copy, "1 file of 0 bytes, 0 told, shifts []", "what is there when the copy begins");
  same(
      at_publish,
      "1 file of " + std::to_string(plan->splice.bytes) + " bytes, " + std::to_string(progress.size()) +
          " told, shifts []",
      "what is there when the publication begins");
  expect(
      staged.size() == 39 && staged.substr(0, 7) == "export-" && staged.substr(13, 8) == "\nexport-" &&
          staged.substr(27) == "/video.mp4\n|" && staged.substr(7, 6) == staged.substr(21, 6),
      "The video is staged as work/export-XXXXXX/video.mp4: [" + staged + "]");
  expect(exported->outcome == VideoOutcome::kWritten && exported->file == videos / (name + "-v1.mp4"), "As version 1");
  expect(fs::is_empty(game / "_hockeymon" / "shifts" / "work"), "The staging directory is gone");
  expect(Slurp(exported->file) == CutOf(*source, *plan), "The video is the cut of the plan, byte for byte");
  expect(fs::file_size(exported->file) == plan->splice.bytes, "And as large as the plan said");
  expect(
      !progress.empty() && progress.back().first == plan->splice.bytes && progress.back().second == plan->splice.bytes,
      "Progress is told up to the last byte");
  const auto sidecar = ReadVideoSidecar(videos / (name + "-v1.mp4" + kVideoSidecarSuffix));
  expect(sidecar.ok(), "Its sidecar reads: " + Said(sidecar.status()));
  if (sidecar.ok()) {
    expect(sidecar->created_utc == kStamp && sidecar->plan_sha256 == plan->sha256, "It holds the plan's hash and when");
    same(Ranges(*sidecar), "307000-330000@0", "its range");
    // A position in the video is the game time the sidecar says: here the cut began where it was asked to.
    expect(GameTimeAt(*sidecar, 0) == 307000 && GameTimeAt(*sidecar, 22999) == 329999, "Positions to game time");
  }
  struct stat status {};
  expect(
      ::stat(exported->file.c_str(), &status) == 0 &&
          (status.st_mode & 0777) ==
              (0666 &
               ~[] {
                 const mode_t mask = ::umask(0);
                 ::umask(mask);
                 return mask;
               }()),
      "The video has the mode any new file gets");
  // The inventory names no video: nothing of GAME/shifts is registered.
  expect(hm::game_storage::RefreshManifest(game, "shifts").ok(), "The inventory is refreshed");
  const std::string inventory = Slurp(game / "_hockeymon" / "manifest.json");
  expect(
      inventory.find(name) == std::string::npos && inventory.find("\"shifts/") == std::string::npos &&
          inventory.find("_hockeymon/shifts/imported-first.json") != std::string::npos,
      "The inventory lists the list and no video");

  // A second run writes nothing: the newest video is this plan's.
  source = OpenVideoSource(Request(game));
  plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  same(plan->current, name + "-v1.mp4", "the plan knows its video is there");
  same(plan->next_name, name + "-v2.mp4", "and what a new one would be called");
  const std::string after_first = Tree(game);
  // Even an export that is asked for all the same finds it under the lock, and tells no step: nothing is staged.
  stages.clear();
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      exported.ok() && exported->outcome == VideoOutcome::kCurrent && exported->file == videos / (name + "-v1.mp4"),
      "A second export writes nothing: " + Said(exported.status()));
  same(Tree(game), after_first, "the game after a second export");
  same(Told(stages), "", "the steps of an export that finds its video current");

  // Another plan is another version; the first stays.
  auto all = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kAll);
  expect(all.ok() && all->current.empty(), "With the uncertain shift the plan is another");
  exported = ExportPlayerVideo(*source, *all, How());
  expect(exported.ok() && exported->file == videos / (name + "-v2.mp4"), "It is version 2");
  expect(fs::exists(videos / (name + "-v1.mp4")), "Version 1 stays");
  // Now the first plan is not the newest any more: cut again, it is version 3.
  plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(plan->current.empty() && plan->next_name == name + "-v3.mp4", "The older plan is not current");
  // A review file has versions of its own.
  auto review = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kUncertain);
  exported = ExportPlayerVideo(*source, *review, How());
  expect(exported.ok() && exported->file == videos / (name + "-review-v1.mp4"), "A review file is its own version 1");
  expect(ReadVideoSidecar(exported->file.string() + kVideoSidecarSuffix)->form == "review", "Its sidecar says review");

  // A name that appears while the video is cut is not replaced: the video takes the next.
  how = How();
  std::vector<std::string> offered;
  how.before_publish = [&](const std::string& candidate) {
    offered.push_back(candidate);
    if (offered.size() <= 2)
      Spit(videos / candidate, "somebody else's");
  };
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      exported.ok() && exported->file == videos / (name + "-v5.mp4"),
      "Two names were taken meanwhile: " + Said(exported.status()));
  expect(
      offered == std::vector<std::string>({name + "-v3.mp4", name + "-v4.mp4", name + "-v5.mp4"}),
      "Each next version was tried");
  same(Slurp(videos / (name + "-v3.mp4")), "somebody else's", "what stood under the name was not replaced");
  expect(!fs::exists(videos / (name + "-v3.mp4" + kVideoSidecarSuffix)), "And got no sidecar");

  // No picture may share a video's stem: another repository's cleaning removes such a picture. A version
  // under which a picture stands is passed over.
  Spit(videos / (name + "-v6.png"), "a picture");
  Spit(videos / (name + "-v7.mp4" + kVideoSidecarSuffix), "a sidecar whose video is gone");
  // The newest video is still version 5, which is this plan's: a picture and a sidecar are no video.
  plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  same(plan->current, name + "-v5.mp4", "the newest video under a picture and a lone sidecar");
  auto certain = PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain);
  expect(certain->next_name == name + "-v8.mp4", "A picture and a lone sidecar each take a version");
  exported = ExportPlayerVideo(*source, *certain, How());
  expect(exported.ok() && exported->file == videos / (name + "-v8.mp4"), "The video is version 8");
  same(Slurp(videos / (name + "-v6.png")), "a picture", "the picture stays");
  // A directory of a video's name is no video either, and takes its version all the same.
  fs::create_directory(videos / (name + "-v9.mp4"));
  certain = PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain);
  expect(
      certain->current == name + "-v8.mp4" && certain->next_name == name + "-v10.mp4",
      "A directory named as a video: " + certain->current + ", " + certain->next_name);
  // A newest video without a sidecar is nobody's plan: nothing is current.
  Spit(videos / (name + "-v10.mp4"), "a video without a sidecar");
  certain = PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain);
  expect(
      certain->current.empty() && certain->next_name == name + "-v11.mp4",
      "A newest video without a sidecar: " + certain->current + ", " + certain->next_name);
  // Nor one whose sidecar does not read.
  Spit(videos / (name + "-v10.mp4" + kVideoSidecarSuffix), "{\"schema\": \"hstream-shift-video-v1\"}");
  expect(
      PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain)->current.empty(),
      "A newest video whose sidecar is no sidecar");

  // What a dead export left under work/ is removed by the next one.
  const fs::path work = game / "_hockeymon" / "shifts" / "work";
  fs::create_directories(work / "export-dead01");
  Spit(work / "export-dead01" / "video.mp4", std::string(1000, 'x'));
  Spit(work / "leftover.tmp", "x");
  auto other = PlanPlayerVideo(*source, kPlayer, Video(2000, 2000), Inclusion::kCertain);
  exported = ExportPlayerVideo(*source, *other, How());
  expect(exported.ok(), "An export after a dead one: " + Said(exported.status()));
  expect(fs::is_empty(work), "What the dead export left is gone, and so is this export's staging");

  // The free space: a video that does not fit is not cut.
  how = How();
  uint64_t free = 0;
  how.free_bytes = [&](int) -> absl::StatusOr<uint64_t> { return free; };
  auto more = PlanPlayerVideo(*source, kPlayer, Video(2500, 2500), Inclusion::kCertain);
  const std::string tree = Tree(game);
  const uint64_t needed = more->splice.bytes + [&] {
    VideoSidecar with_stamp = more->sidecar;
    with_stamp.created_utc = kStamp;
    return PrintVideoSidecar(with_stamp)->size();
  }();
  free = needed - 1;
  exported = ExportPlayerVideo(*source, *more, how);
  expect(
      Holds(
          exported.status(),
          absl::StatusCode::kFailedPrecondition,
          "the video of home:17 is " + std::to_string(needed) + " bytes and " + game.string() + " has " +
              std::to_string(needed - 1) + " free: nothing is cut"),
      "A video a byte larger than the free space: " + Said(exported.status()));
  same(Tree(game), tree, "nothing was written");
  free = needed;
  exported = ExportPlayerVideo(*source, *more, how);
  expect(
      exported.ok() && exported->outcome == VideoOutcome::kWritten,
      "A video that just fits: " + Said(exported.status()));
  how.free_bytes = [](int) -> absl::StatusOr<uint64_t> { return absl::UnknownError("the filesystem does not say"); };
  auto last = PlanPlayerVideo(*source, kPlayer, Video(2700, 2700), Inclusion::kCertain);
  expect(absl::IsUnknown(ExportPlayerVideo(*source, *last, how).status()), "A filesystem that does not say");
  expect(FreeBytes(game).ok() && *FreeBytes(game) > 0, "The game's filesystem says how much is free");
  expect(!FreeBytes(game / "no-such-directory").ok(), "A directory that is not there has no free space to say");

  // A tree deeper than an export stages is not an export's leaving: the next export removes what lies one
  // directory deep and leaves what lies deeper, with the directories that hold it.
  {
    const fs::path deep = NewGame();
    SaveList(deep, Imported({{10000, 25000}}));
    const fs::path under = deep / "_hockeymon" / "shifts" / "work";
    fs::create_directories(under / "tree" / "deeper");
    Spit(under / "tree" / "file", "x");
    Spit(under / "tree" / "deeper" / "file", "x");
    const auto from = OpenVideoSource(Request(deep));
    const auto only = PlanPlayerVideo(*from, kPlayer, Video(), Inclusion::kCertain);
    const size_t open = OpenDescriptors();
    expect(ExportPlayerVideo(*from, *only, How()).ok(), "An export beside a deeper tree");
    same(Tree(under), "tree\ntree/deeper\ntree/deeper/file\n", "what the export left under work/");
    expect(OpenDescriptors() == open, "The cleaning leaves no directory open");
  }

  // A sidecar whose video is gone names no current video, in a directory that holds no video at all too: the
  // plan is cut again, under the version after the one the sidecar's name takes.
  {
    const fs::path lone = NewGame();
    SaveList(lone, Imported({{10000, 25000}}));
    const auto from = OpenVideoSource(Request(lone));
    auto only = PlanPlayerVideo(*from, kPlayer, Video(), Inclusion::kCertain);
    const auto written = ExportPlayerVideo(*from, *only, How());
    expect(written.ok() && written->file == lone / "shifts" / (name + "-v1.mp4"), "A first video of a new game");
    fs::remove(lone / "shifts" / (name + "-v1.mp4"));
    only = PlanPlayerVideo(*from, kPlayer, Video(), Inclusion::kCertain);
    expect(
        only->current.empty() && only->next_name == name + "-v2.mp4",
        "A sidecar alone in the directory: " + only->current + ", " + only->next_name);
  }

  // The sidecar cannot be written once the video is published (here the process may write no file any more
  // from that moment): the video stays and is said to be there without its sidecar, and the staging is gone.
  {
    const fs::path full = NewGame();
    SaveList(full, Imported({{10000, 25000}}));
    const auto from = OpenVideoSource(Request(full));
    const auto only = PlanPlayerVideo(*from, kPlayer, Video(), Inclusion::kCertain);
    struct rlimit limit {};
    ::getrlimit(RLIMIT_FSIZE, &limit);
    const rlim_t allowed = limit.rlim_cur;
    ::signal(SIGXFSZ, SIG_IGN);
    how = How();
    how.before_publish = [&](const std::string&) {
      limit.rlim_cur = 0;
      ::setrlimit(RLIMIT_FSIZE, &limit);
    };
    const size_t open = OpenDescriptors();
    const auto half = ExportPlayerVideo(*from, *only, how);
    limit.rlim_cur = allowed;
    ::setrlimit(RLIMIT_FSIZE, &limit);
    ::signal(SIGXFSZ, SIG_DFL);
    const fs::path published = full / "shifts" / (name + "-v1.mp4");
    expect(
        Holds(
            half.status(),
            absl::StatusCode::kUnknown,
            "the video is published as " + published.string() +
                ", but its sidecar is not: cannot write the staged sidecar: File too large"),
        "A sidecar that cannot be written: " + Said(half.status()));
    same(Tree(full / "shifts"), name + "-v1.mp4\n", "what the game's videos hold then");
    expect(fs::is_empty(full / "_hockeymon" / "shifts" / "work"), "The staging is gone");
    expect(OpenDescriptors() == open, "And no descriptor stays open");
    // Such a video is nobody's plan: the next export cuts it again as the next version.
    const auto again = PlanPlayerVideo(*from, kPlayer, Video(), Inclusion::kCertain);
    expect(again->current.empty() && again->next_name == name + "-v2.mp4", "A video without a sidecar is not current");
  }
}

// Versions at their ends: which file is a video, the last version a name carries, and how many names an
// export tries.
void Versions() {
  const std::string name = "game-a-shifts-home-17-program_4k-3";
  // A sidecar alone under version 0, with the plan's hash: no video is there, so none is current, and the
  // plan is cut.
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}));
    const fs::path videos = game / "shifts";
    const auto source = OpenVideoSource(Request(game));
    auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(source.ok() && plan.ok(), "A game for a sidecar under version 0");
    VideoSidecar stamped = plan->sidecar;
    stamped.created_utc = kStamp;
    const auto text = PrintVideoSidecar(stamped);
    fs::create_directory(videos);
    Spit(videos / (name + "-v0.mp4" + kVideoSidecarSuffix), *text);
    plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(
        plan->current.empty() && plan->next_name == name + "-v1.mp4",
        "A sidecar alone under version 0: [" + plan->current + "], " + plan->next_name);
    auto exported = ExportPlayerVideo(*source, *plan, How());
    expect(
        exported.ok() && exported->outcome == VideoOutcome::kWritten && exported->file == videos / (name + "-v1.mp4"),
        "The export finds no video there either, and cuts: " + Said(exported.status()));
    // A file that somebody named version 0 is a video like another. It is older than version 1, which stays
    // the current one; once version 1 is gone it is the newest, and current by the sidecar beside it.
    Spit(videos / (name + "-v0.mp4"), "a video somebody named");
    same(
        PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain)->current,
        name + "-v1.mp4",
        "the newest video beside one under version 0");
    fs::remove(videos / (name + "-v1.mp4"));
    same(
        PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain)->current,
        name + "-v0.mp4",
        "a video under version 0, with its sidecar, is one that is there");
    // A file whose name reads as a version and is not written as an export writes one is not the video that
    // version's sidecar is the record of: version 1 is named as current only while its own file is there.
    fs::remove(videos / (name + "-v0.mp4"));
    Spit(videos / (name + "-v001.mp4"), "a file somebody named");
    plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(
        plan->current.empty() && plan->next_name == name + "-v2.mp4",
        "A file named with zeros before its version: [" + plan->current + "], " + plan->next_name);
  }
  // The last version a name carries is 999999999: nine digits, which is what is read back. It is given, and
  // is current afterwards; past it nothing is cut, and the look says so in the export's words.
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}));
    const fs::path videos = game / "shifts", work = game / "_hockeymon" / "shifts" / "work";
    const auto source = OpenVideoSource(Request(game));
    fs::create_directory(videos);
    Spit(videos / (name + "-v999999998.txt"), "a note somebody left");
    auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(source.ok() && plan.ok(), "A game whose name has one version left");
    same(plan->next_name, name + "-v999999999.mp4", "the last version a name carries");
    same(Said(CheckPlayerVideoExport(*source, *plan, How())), "OK", "a look at a name with one version left");
    const std::string none_left = "FAILED_PRECONDITION: " + videos.string() + " holds version 999999999 of " + name +
        ", the highest a video's name carries: no later version can be named";
    // The last name is taken while the video is cut: no version past it is tried, nothing is published, and
    // the staging is gone.
    VideoExport how = How();
    std::vector<std::string> offered;
    how.before_publish = [&](const std::string& candidate) {
      offered.push_back(candidate);
      Spit(videos / candidate, "somebody else's");
    };
    auto exported = ExportPlayerVideo(*source, *plan, how);
    same(Said(exported.status()), none_left, "an export whose last name is taken meanwhile");
    expect(
        offered == std::vector<std::string>({name + "-v999999999.mp4"}),
        "One name is tried and none past it: " + std::to_string(offered.size()));
    expect(fs::is_empty(work), "The staged video is gone");
    // With that name there, the look and the export refuse before anything is staged, in the same words.
    plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    const std::string tree = Tree(game);
    same(Said(CheckPlayerVideoExport(*source, *plan, How())), none_left, "a look at a name with no version left");
    std::vector<VideoStage> stages;
    how = How();
    how.stage = [&](VideoStage stage) { stages.push_back(stage); };
    same(Said(ExportPlayerVideo(*source, *plan, how).status()), none_left, "the export of a name with no version left");
    same(Told(stages), "", "the steps of an export that has no version to give");
    same(Tree(game), tree, "nothing was written for it");
    // The last version is a video's like any other: it is given, and read back as the current one.
    fs::remove(videos / (name + "-v999999999.mp4"));
    exported = ExportPlayerVideo(*source, *plan, How());
    expect(
        exported.ok() && exported->outcome == VideoOutcome::kWritten &&
            exported->file == videos / (name + "-v999999999.mp4"),
        "The last version is given: " + Said(exported.status()));
    same(
        PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain)->current,
        name + "-v999999999.mp4",
        "the last version is current");
    exported = ExportPlayerVideo(*source, *plan, How());
    expect(exported.ok() && exported->outcome == VideoOutcome::kCurrent, "And the same plan is not cut again");
    // Another plan of that name has no version left.
    const auto other = PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain);
    expect(other.ok() && other->current.empty(), "Another plan under the last version");
    same(
        Said(CheckPlayerVideoExport(*source, *other, How())),
        none_left,
        "a look at another plan under the last version");
    same(Said(ExportPlayerVideo(*source, *other, How()).status()), none_left, "its export");
  }
  // Names that are taken as fast as they are tried: an export tries 1,000 and gives up, and what it staged is
  // gone.
  {
    const fs::path game = NewGame();
    SaveList(game, Imported({{10000, 25000}}));
    const fs::path videos = game / "shifts";
    const auto source = OpenVideoSource(Request(game));
    const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(source.ok() && plan.ok(), "A game whose names are taken");
    VideoExport how = How();
    std::vector<std::string> tried;
    how.before_publish = [&](const std::string& candidate) {
      tried.push_back(candidate);
      Spit(videos / candidate, "taken");
    };
    const auto exported = ExportPlayerVideo(*source, *plan, how);
    same(
        Said(exported.status()),
        "UNKNOWN: cannot publish the video as " + (videos / (name + "-v1000.mp4")).string() + ": File exists",
        "an export whose every name is taken");
    expect(
        tried.size() == 1000 && tried.front() == name + "-v1.mp4" && tried.back() == name + "-v1000.mp4",
        "1,000 names are tried: " + std::to_string(tried.size()));
    expect(fs::is_empty(game / "_hockeymon" / "shifts" / "work"), "Nothing that was staged is left");
  }
}

// What stops an export, and what it leaves.
void Stops() {
  const fs::path game = NewGame();
  SaveList(game, Imported({{10000, 25000}}));
  const fs::path videos = game / "shifts";
  const auto source = OpenVideoSource(Request(game));
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(source.ok() && plan.ok(), "A game to export from");

  // A stop during the cut: nothing is published, and the staging is gone. The export says that the copy
  // began and that what was staged is given up, while the staged file is still there.
  VideoExport how = How();
  std::atomic<int> asked{0};
  how.waiting.cancelled = [&] { return asked++ > 0; };
  std::vector<VideoStage> stages;
  std::string given_up;
  how.stage = [&](VideoStage stage) {
    stages.push_back(stage);
    if (stage == VideoStage::kDiscard)
      given_up = Tree(game / "_hockeymon" / "shifts" / "work");
  };
  auto exported = ExportPlayerVideo(*source, *plan, how);
  same(Said(exported.status()), "CANCELLED: The cut was stopped", "a stopped export says what the cut says");
  expect(fs::is_empty(videos), "A stopped export leaves the directory and no file in it");
  expect(fs::is_empty(game / "_hockeymon" / "shifts" / "work"), "Its staging is gone");
  same(Told(stages), "copy discard", "the steps of an export that is stopped in its copy");
  expect(
      given_up.size() == 38 && given_up.substr(0, 7) == "export-" && given_up.substr(13, 8) == "\nexport-" &&
          given_up.substr(27) == "/video.mp4\n",
      "The staged file is there when it is given up: [" + given_up + "]");
  // A stop after the last byte, before the video has its name: the publication had begun.
  how = How();
  bool done = false;
  how.progress = [&](uint64_t written, uint64_t total) { done = written == total; };
  how.waiting.cancelled = [&] { return done; };
  stages.clear();
  how.stage = [&](VideoStage stage) { stages.push_back(stage); };
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      Holds(exported.status(), absl::StatusCode::kCancelled, "stopped before the video was published"),
      "A stop after the last byte: " + Said(exported.status()));
  expect(fs::is_empty(videos), "Nothing is published");
  expect(fs::is_empty(game / "_hockeymon" / "shifts" / "work"), "And its staging is gone");
  same(Told(stages), "copy publish discard", "the steps of an export that is stopped after its last byte");

  // A `shifts` that is a symbolic link, or a file: refused by name, since the staged file is linked into it.
  fs::remove(videos);
  const fs::path elsewhere = Scratch();
  fs::create_directory_symlink(elsewhere, videos);
  stages.clear();
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      Holds(
          exported.status(),
          absl::StatusCode::kFailedPrecondition,
          videos.string() +
              " is a symbolic link or no directory: players' videos are written into a directory of "
              "the game itself"),
      "A shifts that is a symbolic link: " + Said(exported.status()));
  same(Told(stages), "", "the steps of an export that is refused before anything is staged");
  expect(fs::is_empty(elsewhere), "Nothing is written through the link");
  expect(
      PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain)->current.empty(), "And nothing read through it");
  fs::remove(videos);
  Spit(videos, "a file");
  exported = ExportPlayerVideo(*source, *plan, How());
  expect(absl::IsFailedPrecondition(exported.status()), "A shifts that is a file: " + Said(exported.status()));
  fs::remove(videos);

  // An operation owns the game: nothing is written, and the owner's record is said.
  const fs::path state = game / "_hockeymon";
  Spit(
      state / "game-operation.yaml",
      "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
      "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
      "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n");
  exported = ExportPlayerVideo(*source, *plan, How());
  expect(
      Holds(exported.status(), absl::StatusCode::kAborted, "an operation owns this game: pipeline made-up-run"),
      "A game an operation owns: " + Said(exported.status()));
  expect(!fs::exists(videos), "Nothing is written into an owned game");
  fs::remove(state / "game-operation.yaml");

  // The game's admission is busy, as during a save of its settings: asked again for as long as the patience,
  // then given up; let go inside that time, the export goes on.
  const int admission = ::open((state / ".game-operation.lock").c_str(), O_RDWR);
  expect(admission >= 0 && ::flock(admission, LOCK_EX) == 0, "The admission is held");
  how = How();
  how.patience = std::chrono::milliseconds(200);
  auto began = std::chrono::steady_clock::now();
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      Holds(exported.status(), absl::StatusCode::kAborted, "the game's admission stayed busy for 200 ms"),
      "A busy admission: " + Said(exported.status()));
  expect(
      std::chrono::steady_clock::now() - began >= std::chrono::milliseconds(200), "It was asked again for that long");
  expect(!fs::exists(videos), "Nothing is written meanwhile");
  how.patience = std::chrono::milliseconds(20000);
  std::thread release([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    ::flock(admission, LOCK_UN);
  });
  exported = ExportPlayerVideo(*source, *plan, how);
  release.join();
  ::close(admission);
  expect(
      exported.ok() && exported->outcome == VideoOutcome::kWritten,
      "An admission let go in time: " + Said(exported.status()));

  // Another shift command holds the lock: with no waiting the export gives up at once.
  const int lock = ::open((state / "shifts" / ".lock").c_str(), O_RDWR);
  expect(lock >= 0 && ::flock(lock, LOCK_EX) == 0, "The shift lock is held");
  how = How();
  how.waiting.wait = false;
  const auto second = PlanPlayerVideo(*source, kPlayer, Video(1000, 1000), Inclusion::kCertain);
  exported = ExportPlayerVideo(*source, *second, how);
  expect(
      Holds(exported.status(), absl::StatusCode::kAborted, "another shift command holds this game's shift lock"),
      "A held shift lock: " + Said(exported.status()));
  // Waiting, it is told that it waits and goes on when the lock is free.
  how.waiting.wait = true;
  std::atomic<int> told{0};
  how.waiting.told = [&] { ++told; };
  std::thread unlock([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    ::flock(lock, LOCK_UN);
  });
  exported = ExportPlayerVideo(*source, *second, how);
  unlock.join();
  ::close(lock);
  expect(exported.ok() && told >= 1, "An export that waited for the lock: " + Said(exported.status()));

  // The list changed since the plan was made: nothing is written, and the caller is told to read it again.
  SaveList(game, Imported({{10000, 26000}}));
  const auto third = PlanPlayerVideo(*source, kPlayer, Video(1500, 1500), Inclusion::kCertain);
  const std::string tree = Tree(game);
  exported = ExportPlayerVideo(*source, *third, How());
  expect(exported.ok() && exported->outcome == VideoOutcome::kStale && exported->file.empty(), "A list that changed");
  same(Tree(game), tree, "nothing was written from the older list");
  // So did corrections that appeared.
  const auto fresh = OpenVideoSource(Request(game));
  const auto fourth = PlanPlayerVideo(*fresh, kPlayer, Video(1500, 1500), Inclusion::kCertain);
  WriteCorrections(game, {{"span", 20000, 22000}});
  exported = ExportPlayerVideo(*fresh, *fourth, How());
  expect(exported.ok() && exported->outcome == VideoOutcome::kStale, "Corrections that appeared");
  // And a list that is gone.
  const auto newest = OpenVideoSource(Request(game));
  const auto fifth = PlanPlayerVideo(*newest, kPlayer, Video(1500, 1500), Inclusion::kCertain);
  fs::remove(ListPath(game, "imported-first"));
  exported = ExportPlayerVideo(*newest, *fifth, How());
  expect(exported.ok() && exported->outcome == VideoOutcome::kStale, "A list that is gone");

  // An archive that changed since its index was read is not cut.
  const fs::path changed = NewGame();
  SaveList(changed, Imported({{10000, 25000}}));
  const auto changed_source = OpenVideoSource(Request(changed));
  const auto changed_plan = PlanPlayerVideo(*changed_source, kPlayer, Video(), Inclusion::kCertain);
  std::ofstream(changed / kArchive, std::ios::binary | std::ios::app) << "more";
  exported = ExportPlayerVideo(*changed_source, *changed_plan, How());
  expect(!exported.ok(), "An archive that grew since its index was read: " + Said(exported.status()));
  expect(
      fs::is_empty(changed / "shifts") && fs::is_empty(changed / "_hockeymon" / "shifts" / "work"),
      "Nothing is left of it");
}

// A game without private state: the first export makes it, as the first document would.
// What an export is refused for besides, each before a byte of a video is written, and in which order.
void Refusals() {
  const fs::path game = NewGame();
  SaveList(game, Imported({{10000, 25000}}));
  const fs::path state = game / "_hockeymon", videos = game / "shifts";
  const fs::path list = ListPath(game, "imported-first");
  const auto source = OpenVideoSource(Request(game));
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(source.ok() && plan.ok(), "A game to export from");
  const std::string owner =
      "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
      "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
      "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n";

  // An owner is looked for before the shift lock is asked for: with both in the way, the owner is what is said.
  const int lock = ::open((state / "shifts" / ".lock").c_str(), O_RDWR);
  expect(lock >= 0 && ::flock(lock, LOCK_EX) == 0, "The shift lock is held");
  Spit(state / "game-operation.yaml", owner);
  VideoExport how = How();
  how.waiting.wait = false;
  auto exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      Holds(exported.status(), absl::StatusCode::kAborted, "an operation owns this game: pipeline made-up-run"),
      "An owner and a held lock: " + Said(exported.status()));
  // And it is looked for again under the lock: an owner that came while the export waited for the lock.
  fs::remove(state / "game-operation.yaml");
  how.waiting.wait = true;
  bool came = false;
  how.waiting.told = [&] {
    if (!came) {
      Spit(state / "game-operation.yaml", owner);
      ::flock(lock, LOCK_UN);
    }
    came = true;
  };
  exported = ExportPlayerVideo(*source, *plan, how);
  expect(
      came && Holds(exported.status(), absl::StatusCode::kAborted, "an operation owns this game: pipeline made-up-run"),
      "An owner that came during the wait for the lock: " + Said(exported.status()));
  expect(!fs::exists(videos), "Nothing is written into a game that got an owner");
  ::close(lock);
  fs::remove(state / "game-operation.yaml");

  // A sidecar that could not be written is found before the video is cut: a time that is none.
  how = How();
  how.created_utc = "now";
  exported = ExportPlayerVideo(*source, *plan, how);
  same(
      Said(exported.status()),
      "INVALID_ARGUMENT: created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ",
      "an export without a time for its sidecar");
  expect(!fs::exists(videos), "Nothing is made for it");

  // The work directory is no directory: said in so many words.
  fs::remove_all(state / "shifts" / "work");
  Spit(state / "shifts" / "work", "a file");
  exported = ExportPlayerVideo(*source, *plan, How());
  expect(
      Holds(
          exported.status(),
          absl::StatusCode::kFailedPrecondition,
          (state / "shifts" / "work").string() + " is not a directory of the game"),
      "A work directory that is a file: " + Said(exported.status()));
  expect(!fs::exists(videos), "Nothing is made for that either");
  fs::remove(state / "shifts" / "work");

  // The list, and the game's corrections, when the export looks at them again under the lock: one that cannot
  // be read is said by its file, and nothing is cut.
  const std::string kept = Slurp(list);
  Spit(list, std::string(kMaximumShiftListBytes + 1, ' '));
  exported = ExportPlayerVideo(*source, *plan, How());
  same(
      Said(exported.status()),
      "INVALID_ARGUMENT: " + list.string() + " is larger than a shift list (4194304 bytes at most)",
      "a list that grew past a list's size under the plan");
  Spit(list, kept);
  Spit(CorrectionsPath(game), std::string(kMaximumCorrectionsBytes + 1, ' '));
  exported = ExportPlayerVideo(*source, *plan, How());
  same(
      Said(exported.status()),
      "INVALID_ARGUMENT: " + CorrectionsPath(game).string() +
          " is larger than a game's corrections (1048576 bytes at most)",
      "corrections past their size under the plan");
  fs::remove(CorrectionsPath(game));
  expect(!fs::exists(videos), "Nothing was cut meanwhile");

  // A plan that holds nothing is none to export, and a directory that is not there has no free space to say.
  PlayerVideoPlan empty;
  empty.player = kPlayer;
  same(
      Said(ExportPlayerVideo(*source, empty, How()).status()),
      "INVALID_ARGUMENT: the plan of home:17 holds nothing to cut",
      "an export of an empty plan");
  same(
      Said(FreeBytes(game / "no-such-directory").status()),
      "UNKNOWN: cannot open " + (game / "no-such-directory").string() + ": No such file or directory",
      "the free space of a directory that is not there");
  // A directory nothing can be made in, for one who is not the superuser: the staging directory under work/
  // first, then GAME/shifts, where the cut is made and then cannot get its name. Each failure says what could
  // not be made, and the second leaves no staged file behind.
  if (::geteuid() != 0) {
    const fs::path work = state / "shifts" / "work";
    fs::create_directories(work);
    fs::permissions(work, fs::perms::owner_read | fs::perms::owner_exec);
    exported = ExportPlayerVideo(*source, *plan, How());
    fs::permissions(work, fs::perms::owner_all);
    same(
        Said(exported.status()),
        "UNKNOWN: cannot make a staging directory under " + work.string() + ": Permission denied",
        "a work directory nothing can be made in");
    expect(fs::is_empty(videos), "GAME/shifts was made and holds nothing");
    fs::permissions(videos, fs::perms::owner_read | fs::perms::owner_exec);
    exported = ExportPlayerVideo(*source, *plan, How());
    fs::permissions(videos, fs::perms::owner_all);
    same(
        Said(exported.status()),
        "UNKNOWN: cannot publish the video as " + (videos / "game-a-shifts-home-17-program_4k-3-v1.mp4").string() +
            ": Permission denied",
        "a video directory nothing can be linked into");
    expect(fs::is_empty(videos) && fs::is_empty(work), "Neither a video nor a staged file is left");
  }
  // A sidecar that cannot get its name, here because a directory stands under it: the video is published, and
  // what is said names it and what its sidecar lacks.
  how = How();
  how.before_publish = [&](const std::string& candidate) {
    fs::create_directory(videos / (candidate + kVideoSidecarSuffix));
  };
  exported = ExportPlayerVideo(*source, *plan, how);
  const fs::path first = videos / "game-a-shifts-home-17-program_4k-3-v1.mp4";
  same(
      Said(exported.status()),
      "UNKNOWN: the video is published as " + first.string() + ", but its sidecar is not: cannot publish the sidecar " +
          first.string() + kVideoSidecarSuffix + ": File exists",
      "a sidecar whose name is taken");
  expect(
      fs::is_regular_file(first) && fs::is_empty(state / "shifts" / "work"), "The video is there, the staging is not");
  // Such a video is nobody's plan: the same plan is cut again, as the next version, with its sidecar.
  exported = ExportPlayerVideo(*source, *plan, How());
  expect(
      exported.ok() && exported->outcome == VideoOutcome::kWritten &&
          exported->file == videos / "game-a-shifts-home-17-program_4k-3-v2.mp4" &&
          ReadVideoSidecar(exported->file.string() + kVideoSidecarSuffix).ok(),
      "The export goes on: " + Said(exported.status()));
}

// What a dry run asks of an export, without a write: things the export refuses before it stages a video. The
// look at a name's last version is with the versions (`Versions`), and no case has a GAME/shifts on another
// filesystem.
void Looks() {
  const fs::path game = NewGame();
  SaveList(game, Imported({{10000, 25000}}));
  const fs::path videos = game / "shifts";
  const auto source = OpenVideoSource(Request(game));
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  expect(source.ok() && plan.ok(), "A game to look at");
  const std::string tree = Tree(game);
  const size_t open = OpenDescriptors();
  const auto look = [&](const VideoExport& how) { return Said(CheckPlayerVideoExport(*source, *plan, how)); };

  // A game that only has a list, and the empty work directory the list's save left: GAME/shifts is not there,
  // and is not made.
  same(look(How()), "OK", "a look at a game that only has a list");

  // The free space: the video with its sidecar has to fit.
  VideoExport tight = How();
  uint64_t free = 0;
  tight.free_bytes = [&](int) -> absl::StatusOr<uint64_t> { return free; };
  const uint64_t needed = plan->splice.bytes + [&] {
    VideoSidecar with_stamp = plan->sidecar;
    with_stamp.created_utc = kStamp;
    return PrintVideoSidecar(with_stamp)->size();
  }();
  free = needed;
  same(look(tight), "OK", "a look at a video that just fits");
  free = needed - 1;
  const std::string too_large = "FAILED_PRECONDITION: the video of home:17 is " + std::to_string(needed) +
      " bytes and " + game.string() + " has " + std::to_string(needed - 1) + " free: nothing is cut";
  same(look(tight), too_large, "a look at a video a byte larger than the free space");
  VideoExport silent = How();
  silent.free_bytes = [](int) -> absl::StatusOr<uint64_t> { return absl::UnknownError("the filesystem does not say"); };
  same(look(silent), "UNKNOWN: the filesystem does not say", "a look at a filesystem that does not say");

  // The sidecar's rules: a time that is none, and an archive whose name is not UTF-8, which a plan takes from
  // the archive's file.
  VideoExport timeless = How();
  timeless.created_utc = "now";
  same(
      look(timeless),
      "INVALID_ARGUMENT: created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ",
      "a look without a time for the sidecar");
  PlayerVideoPlan named = *plan;
  named.sidecar.archive_name = "game-\xE9-program-3.mp4";
  const std::string no_text = "INVALID_ARGUMENT: archive.name must be UTF-8";
  same(Said(CheckPlayerVideoExport(*source, named, How())), no_text, "a look at an archive whose name is not UTF-8");
  PlayerVideoPlan empty;
  empty.player = kPlayer;
  same(
      Said(CheckPlayerVideoExport(*source, empty, How())),
      "INVALID_ARGUMENT: the plan of home:17 holds nothing to cut",
      "a look at an empty plan");

  // GAME/shifts: a link and a file are refused; a directory is taken.
  const std::string no_directory = "FAILED_PRECONDITION: " + videos.string() +
      " is a symbolic link or no directory: players' videos are written into a directory of the game itself";
  const fs::path elsewhere = Scratch();
  fs::create_directory_symlink(elsewhere, videos);
  same(look(How()), no_directory, "a look at a shifts that is a symbolic link");
  fs::remove(videos);
  Spit(videos, "a file");
  same(look(How()), no_directory, "a look at a shifts that is a file");
  fs::remove(videos);
  fs::create_directory(videos);
  same(look(How()), "OK", "a look at a shifts that is a directory");
  fs::remove(videos);

  // The private state is asked as the shift lock opens it, each step without following a link. A `work/` that
  // is a file or a link, wherever the link leads, is the lock's to refuse and not the look's: the look asks
  // the shift directory above it, which is the game's.
  const fs::path shifts = game / "_hockeymon" / "shifts", work = shifts / "work";
  fs::remove(work);
  Spit(work, "a file");
  same(look(How()), "OK", "a look at a work that is a file");
  fs::remove(work);
  fs::create_directory_symlink(elsewhere, work);
  same(look(How()), "OK", "a look at a work that is a link to a directory beside the game");
  fs::remove(work);
  fs::create_directory_symlink(game / "no-such-directory", work);
  same(look(How()), "OK", "a look at a work that is a link to nothing");
  fs::remove(work);
  // A link that leads to another filesystem is not followed there: what is linked is not where the export
  // stages, so it is no GAME/shifts on another filesystem than the game's private state. The same for the shift
  // directory as such a link, also where what it leads to holds a `work` of its own.
  const fs::path other = ScratchOnAnotherFilesystem(game);
  if (other.empty()) {
    std::cout << "SKIP: this host gives the test no second filesystem to link a work directory to\n";
  } else {
    fs::create_directory_symlink(other, work);
    same(look(How()), "OK", "a look at a work that is a link to another filesystem");
    fs::remove(work);
    const fs::path aside = game / "_hockeymon" / "shifts-aside";
    fs::rename(shifts, aside);
    fs::create_directory_symlink(other, shifts);
    same(look(How()), "OK", "a look at a shift directory that is a link to another filesystem");
    fs::create_directory(other / "work");
    same(look(How()), "OK", "a look at a shift directory that is a link to one that holds a work directory");
    fs::remove(other / "work");
    fs::remove(shifts);
    fs::rename(aside, shifts);
    expect(fs::is_empty(other), "Nothing is written through a link to another filesystem");
    fs::remove_all(other);
  }
  fs::create_directory(work);
  fs::permissions(work, fs::perms::owner_all);

  // A game that is not there.
  VideoSource gone = *source;
  gone.game = game / "no-such-game";
  same(
      Said(CheckPlayerVideoExport(gone, *plan, How())),
      "UNKNOWN: cannot open " + gone.game.string() + ": No such file or directory",
      "a look at a game that is not there");

  // No look wrote anything, into the game or through the link, or left a descriptor open.
  same(Tree(game), tree, "the game after the looks");
  expect(fs::is_empty(elsewhere), "Nothing is written through the link");
  expect(OpenDescriptors() == open, "A look leaves no descriptor open");

  // The export says each of them in the same words and with the same code, before it stages anything.
  same(Said(ExportPlayerVideo(*source, named, How()).status()), no_text, "the export of that archive");
  same(Said(ExportPlayerVideo(*source, *plan, tight).status()), too_large, "the export of the video that does not fit");
  fs::remove(videos); // the export made it before it asked for the free space
  fs::create_directory_symlink(elsewhere, videos);
  same(Said(ExportPlayerVideo(*source, *plan, How()).status()), no_directory, "the export into a link");
  fs::remove(videos);
  expect(fs::is_empty(game / "_hockeymon" / "shifts" / "work") && fs::is_empty(elsewhere), "Nothing was staged");
}

void FirstState() {
  const fs::path game = NewGame();
  // A list has to be there, so the state is; what an export adds is the admission's lock and its own.
  SaveList(game, Imported({{10000, 25000}}));
  const auto source = OpenVideoSource(Request(game));
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  const auto exported = ExportPlayerVideo(*source, *plan, How());
  expect(exported.ok(), "An export into a game that only has a list: " + Said(exported.status()));
  same(
      Tree(game),
      std::string("_hockeymon\n_hockeymon/.game-operation.lock\n_hockeymon/shifts\n_hockeymon/shifts/.lock\n"
                  "_hockeymon/shifts/imported-first.json\n_hockeymon/shifts/work\n") +
          kArchive +
          "\nshifts\nshifts/game-a-shifts-home-17-program_4k-3-v1.mp4\n"
          "shifts/game-a-shifts-home-17-program_4k-3-v1.mp4.hstream-shift-video.json\n",
      "everything the game holds");
}
// ---- Review files, a game's videos, and whether one still holds what the list says ------------------------

// A sidecar's candidates on one line, as its clips: `c1@10000/0`.
std::string Candidates(const VideoSidecar& sidecar) {
  std::string text;
  for (const VideoClip& row : sidecar.candidates)
    text += (text.empty() ? "" : " ") + ("c" + std::to_string(row.shift)) + "@" + std::to_string(row.at_ms) + "/" +
        std::to_string(row.range);
  return text;
}

void ReviewFiles() {
  // A review file's sidecar says where each candidate it shows is, in a list of its own after the clips.
  VideoSidecar sidecar = Sidecar();
  sidecar.form = "review";
  sidecar.candidates = {
      {3,
       "candidate:home:17:902",
       2,
       902000,
       902500,
       1,
       6000,
       "Candidate c3 \xC2\xB7 Period 2 \xC2\xB7 00:10:02 \xC2\xB7 0.38"},
      {5, "candidate:home:17:810", 0, 810000, 811000, 0, 760, "Candidate c5 \xC2\xB7 00:08:30 \xC2\xB7 0.20"}};
  expect(ValidateVideoSidecar(sidecar).ok(), "A sidecar with candidates holds: " + Said(ValidateVideoSidecar(sidecar)));
  const auto text = PrintVideoSidecar(sidecar);
  expect(text.ok(), "It is written: " + Said(text.status()));
  const std::string tail =
      "      \"title\" : \"Shift 6 of 14\"\n    }\n  ],\n  \"candidates\" : [\n    {\n      \"candidate\" : 3,\n"
      "      \"id\" : \"candidate:home:17:902\",\n      \"period\" : 2,\n      \"span_ms\" : [\n        902000,\n"
      "        902500\n      ],\n      \"range\" : 1,\n      \"at_ms\" : 6000,\n"
      "      \"title\" : \"Candidate c3 \xC2\xB7 Period 2 \xC2\xB7 00:10:02 \xC2\xB7 0.38\"\n    },\n    {\n"
      "      \"candidate\" : 5,\n      \"id\" : \"candidate:home:17:810\",\n      \"span_ms\" : [\n        810000,\n"
      "        811000\n      ],\n      \"range\" : 0,\n      \"at_ms\" : 760,\n"
      "      \"title\" : \"Candidate c5 \xC2\xB7 00:08:30 \xC2\xB7 0.20\"\n    }\n  ]\n}\n";
  expect(
      text.ok() && text->size() > tail.size() && text->compare(text->size() - tail.size(), tail.size(), tail) == 0,
      "The candidates stand after the clips, member by member:\n" + (text.ok() ? *text : std::string()));
  const auto read = ParseVideoSidecar(*text);
  expect(read.ok(), "It is read back: " + Said(read.status()));
  if (read.ok()) {
    same(Candidates(*read), "c3@6000/1 c5@760/0", "the candidates read back");
    expect(
        read->candidates[0].id == "candidate:home:17:902" && read->candidates[0].period == 2 &&
            read->candidates[0].stay_start_ms == 902000 && read->candidates[0].stay_end_ms == 902500 &&
            read->candidates[1].period == 0 && read->candidates[1].title == sidecar.candidates[1].title,
        "With every member");
    same(Clips(*read), "4@3260/0 6@5000/1", "and the clips beside them");
    expect(*PrintVideoSidecar(*read) == *text, "What is read back is what was written");
  }
  // A sidecar without candidates has no such member, and one without the member has none.
  const auto bare = PrintVideoSidecar(Sidecar());
  expect(bare.ok() && bare->find("candidates") == std::string::npos, "A player's video's sidecar names no candidates");
  expect(ParseVideoSidecar(*bare)->candidates.empty(), "And is read with none");
  // A review file of candidates alone has no clip.
  VideoSidecar alone = sidecar;
  alone.clips.clear();
  expect(ValidateVideoSidecar(alone).ok() && ParseVideoSidecar(*PrintVideoSidecar(alone))->clips.empty(), "No clip");

  // Each rule of a candidate, by the member it names.
  struct Fault {
    std::string says;
    void (*change)(VideoSidecar*);
  };
  const std::vector<Fault> faults = {
      {"candidates[0].candidate must be a whole number from 1 to 1099511627776",
       [](VideoSidecar* s) { s->candidates[0].shift = 0; }},
      {"candidates[1].candidate must be a whole number from 1 to 1099511627776",
       [](VideoSidecar* s) { s->candidates[1].shift = (int64_t{1} << 40) + 1; }},
      {"candidates[0].period must be a whole number from 0 to 99",
       [](VideoSidecar* s) { s->candidates[0].period = 100; }},
      {"candidates[0].span_ms[0] must be a whole number from 0 to 86400000",
       [](VideoSidecar* s) { s->candidates[0].stay_start_ms = -1; }},
      {"candidates[0].span_ms[1] must be a whole number from 0 to 86400000",
       [](VideoSidecar* s) { s->candidates[0].stay_end_ms = 86400001; }},
      {"candidates[0].span_ms[1] must be after candidates[0].span_ms[0]",
       [](VideoSidecar* s) { s->candidates[0].stay_end_ms = 902000; }},
      {"candidates[0].id must be candidate:SIDE:NUMBER:SECOND of the video's player and the second its span begins in",
       [](VideoSidecar* s) { s->candidates[0].id = "shift:home:17:902"; }},
      {"candidates[0].id must be candidate:SIDE:NUMBER:SECOND of the video's player and the second its span begins in",
       [](VideoSidecar* s) { s->candidates[0].id = "candidate:home:17:903"; }},
      {"candidates[1].id must be candidate:SIDE:NUMBER:SECOND of the video's player and the second its span begins in",
       [](VideoSidecar* s) { s->candidates[1].id = "candidate:away:17:810"; }},
      {"candidates[0].range must be a whole number from 0 to 1", [](VideoSidecar* s) { s->candidates[0].range = 2; }},
      {"candidates[0].at_ms must lie in the clip's range", [](VideoSidecar* s) { s->candidates[0].at_ms = 3999; }},
      {"candidates[1].at_ms must lie in the clip's range", [](VideoSidecar* s) { s->candidates[1].at_ms = 4000; }},
      {"candidates[0].title must be a line of at most 255 bytes", [](VideoSidecar* s) { s->candidates[0].title = ""; }},
      {"candidates[0].title must be a line of at most 255 bytes",
       [](VideoSidecar* s) { s->candidates[0].title = "two\nlines"; }},
      // A clip's rules are said of the clips as before.
      {"clips[0].id must be shift:SIDE:NUMBER:SECOND of the video's player and the second its stay begins in",
       [](VideoSidecar* s) { s->clips[0].id = "candidate:home:17:812"; }},
      {"clips[1].stay_ms[1] must be after clips[1].stay_ms[0]", [](VideoSidecar* s) { s->clips[1].stay_end_ms = 1; }},
  };
  for (const Fault& fault : faults) {
    VideoSidecar changed = sidecar;
    fault.change(&changed);
    const absl::Status status = ValidateVideoSidecar(changed);
    expect(absl::IsInvalidArgument(status) && status.message() == fault.says, fault.says + ": " + Said(status));
    expect(!PrintVideoSidecar(changed).ok(), "And is not written");
  }
  sidecar.candidates.assign(kMaximumVideoClips + 1, sidecar.candidates[0]);
  expect(
      ValidateVideoSidecar(sidecar).message() == "candidates holds more than 4096 entries",
      "A sidecar holds 4,096 candidates at most: " + Said(ValidateVideoSidecar(sidecar)));
  // What a reader says of a document's candidates.
  const auto with = [&](const std::string& candidates) {
    std::string document = *bare;
    document.insert(document.rfind("\n}"), ",\n  \"candidates\" : " + candidates);
    return ParseVideoSidecar(document).status();
  };
  const std::string row =
      "{\"candidate\": 1, \"id\": \"candidate:home:17:810\", \"span_ms\": [810000, 811000], \"range\": 0, \"at_ms\": "
      "760, \"title\": \"Candidate c1\"}";
  expect(with("[" + row + "]").ok(), "A document with one candidate: " + Said(with("[" + row + "]")));
  expect(with("[]").ok(), "An empty list of candidates");
  const std::vector<std::pair<std::string, std::string>> unread = {
      {"{}", "candidates must be a list"},
      {"[5]", "candidates[0] must be an object"},
      {"[{}]", "candidates[0].candidate is missing"},
      {"[{\"candidate\": 1}]", "candidates[0].id is missing"},
      {"[{\"candidate\": 1, \"id\": \"candidate:home:17:810\"}]", "candidates[0].span_ms is missing"},
      {"[{\"candidate\": 1, \"id\": \"candidate:home:17:810\", \"stay_ms\": [810000, 811000]}]",
       "candidates[0].span_ms is missing"},
      {"[{\"candidate\": 1, \"id\": \"candidate:home:17:810\", \"span_ms\": [810000]}]",
       "candidates[0].span_ms must be the span's start and its end"},
      {"[{\"candidate\": 1, \"id\": \"candidate:home:17:810\", \"span_ms\": [810000, 811000, 5]}]",
       "candidates[0].span_ms holds more than 2 entries"},
      {"[{\"shift\": 1, \"id\": \"candidate:home:17:810\", \"span_ms\": [810000, 811000]}]",
       "candidates[0].candidate is missing"},
  };
  for (const auto& [candidates, says] : unread) {
    const absl::Status status = with(candidates);
    expect(
        absl::IsInvalidArgument(status) && status.message() == says,
        "Candidates written " + candidates + ": " + Said(status));
  }

  // A review file cut from a list with candidates: the shift for review and, beside it, the open candidate,
  // each a row of its own list in the sidecar and a chapter of the video.
  const fs::path game = NewGame();
  ShiftList list = Imported({{10000, 25000}, {40000, 45000, 0.4}}, kArchive, 300000);
  Candidate candidate;
  candidate.start_ms = 350000;
  candidate.end_ms = 355000;
  candidate.decoder = "presence";
  candidate.confidence = 0.38;
  list.players[0].candidates = {candidate};
  SaveList(game, list);
  const auto review = PlanOf(game, Video(), Inclusion::kUncertain);
  expect(review.ok(), "A review file with a candidate: " + Said(review.status()));
  if (review.ok()) {
    // The shift's clip ends where the candidate's begins: one range.
    same(Ranges(review->sidecar), "337000-360000@0", "the review file's range");
    same(Clips(review->sidecar), "2@0/0", "its shift");
    same(Candidates(review->sidecar), "c1@10000/0", "its candidate, ten seconds in");
    same(review->sidecar.candidates[0].id, "candidate:home:17:350", "the candidate's id");
    same(review->sidecar.candidates[0].title, "Candidate c1 \xC2\xB7 00:00:47 \xC2\xB7 0.38", "the candidate's title");
    expect(
        review->sidecar.candidates[0].stay_start_ms == 350000 && review->sidecar.candidates[0].stay_end_ms == 355000,
        "The candidate's span");
    expect(review->clips.candidates == 1 && review->clips.clips.size() == 2, "Two clips, one of them a candidate's");
    expect(review->splice.chapters.size() == 2, "A chapter a clip");
    if (review->splice.chapters.size() == 2)
      same(review->splice.chapters[1].title, "Candidate c1 \xC2\xB7 00:00:47 \xC2\xB7 0.38", "the candidate's chapter");
    expect(
        review->sha256 ==
            PlanSha256(kArchive, review->sidecar.archive_size, 300000, review->asked, review->clips.clips),
        "The plan's hash is over the candidates' clips too");
    // The file is cut and its sidecar read back.
    const auto source = OpenVideoSource(Request(game));
    const auto exported = ExportPlayerVideo(*source, *review, How());
    expect(exported.ok(), "The review file is cut: " + Said(exported.status()));
    if (exported.ok()) {
      const auto written = ReadVideoSidecar(exported->file.string() + kVideoSidecarSuffix);
      expect(written.ok() && Candidates(*written) == "c1@10000/0", "Its sidecar holds the candidate");
    }
  }
  // A player's video of the same list has no candidate, and its plan is another.
  const auto copy = PlanOf(game);
  expect(copy.ok() && copy->sidecar.candidates.empty() && copy->clips.candidates == 0, "A player's video has none");
  // A review file of a player whose shifts are all sure holds his candidates alone.
  const fs::path sure = NewGame();
  list.players[0].shifts.pop_back();
  SaveList(sure, list);
  const auto alone_plan = PlanOf(sure, Video(), Inclusion::kUncertain);
  expect(
      alone_plan.ok() && alone_plan->nothing.empty(),
      "A review file of a candidate alone: " + Said(alone_plan.status()));
  if (alone_plan.ok()) {
    same(Clips(alone_plan->sidecar), "", "no shift");
    same(Candidates(alone_plan->sidecar), "c1@0/0", "one candidate");
    same(Ranges(alone_plan->sidecar), "347000-360000@0", "its range");
  }
  // Which shifts are for review is the source's setting: under a bar of 0.95 the sure shift of 0.9 is too.
  const fs::path barred = NewGame();
  SaveList(barred, Imported({{10000, 25000, 0.9}, {40000, 45000}}, kArchive, 300000));
  VideoSourceRequest request = Request(barred);
  expect(
      !PlanPlayerVideo(*OpenVideoSource(request), kPlayer, Video(), Inclusion::kUncertain)->nothing.empty(),
      "Without a bar nothing is for review");
  request.review = ReviewSettings{0.95, 300000};
  const auto under = PlanPlayerVideo(*OpenVideoSource(request), kPlayer, Video(), Inclusion::kUncertain);
  expect(under.ok() && Clips(under->sidecar) == "1@0/0", "Under a bar of 0.95 the first shift is for review");
  same(
      PlanPlayerVideo(*OpenVideoSource(Request(barred)), kPlayer, Video(), Inclusion::kUncertain)->nothing,
      "home:17 has no shift to cut: of 2 shifts, 2 not for review, which a review file leaves out",
      "why a review file holds nothing");

  // A review file's clips stand by where each begins behind the fit too. A stay of 10 to 52 s over play that
  // ends at 11.5 s and begins again at 40 s is cut in two pieces, and the range of the first cannot be cut:
  // the player's off-time ends where it begins, and it holds no IDR picture from there on. The stay's clip
  // then begins with its second piece, at 40 s, which is after the clip of a second stay of 28 to 30 s that
  // lies in the stoppage. The plan had the first stay's clip first, by where it began then.
  const fs::path moved = NewGame(Sparse());
  ShiftList overlapping = Imported({{10000, 52000, 0.4}, {28000, 30000, 0.4}});
  overlapping.play = std::vector<Span>{{0, 11500}, {40000, 60000}};
  overlapping.play_source = "made-up";
  SaveList(moved, overlapping);
  WriteCorrections(moved, {{"span", 9000, 10000}});
  VideoSettings pieces = Video(0, 0);
  pieces.maximum_stoppage_ms = 10000;
  const auto later = PlanOf(moved, pieces, Inclusion::kUncertain);
  expect(later.ok() && later->nothing.empty(), "A review file of two stays that overlap: " + Said(later.status()));
  if (later.ok() && later->nothing.empty()) {
    same(
        Ranges(later->sidecar),
        "27000-30000@0 39000-52000@3000",
        "the range of the first stay's first piece is left out");
    expect(later->unstartable == 0, "The first stay keeps its second piece, so it is not counted as left out");
    same(Clips(later->sidecar), "2@1000/0 1@4000/1", "the clips by where each begins now");
    expect(
        later->clips.clips.size() == 2 && later->clips.clips[0].shift == 2 && later->clips.clips[1].shift == 1 &&
            later->clips.clips[1].start_ms == 40000,
        "The plan's clips stand in that order, the first stay's from 40 s");
    same(
        later->sidecar.clips[1].title,
        "Shift 1 of 2 \xC2\xB7 00:00:40 \xC2\xB7 0.40",
        "its title says where it begins");
    expect(
        later->splice.chapters.size() == 2 && later->splice.chapters[0].title == later->sidecar.clips[0].title,
        "The chapters are in the order of the clips");
    expect(
        later->sha256 == PlanSha256(kArchive, later->sidecar.archive_size, 0, later->asked, later->clips.clips),
        "The plan's hash is over the clips in that order");
  }
  // A video with the uncertain shifts holds the same two clips as his shifts stand, the first stay's first.
  const auto as_shifts = PlanOf(moved, pieces, Inclusion::kAll);
  expect(
      as_shifts.ok() && as_shifts->nothing.empty() && Clips(as_shifts->sidecar) == "1@4000/1 2@1000/0",
      "A video of the same two stays keeps the order of his shifts: " +
          (as_shifts.ok() ? Clips(as_shifts->sidecar) : Said(as_shifts.status())));
}

void GameVideos() {
  // What stands under GAME/shifts, by the sidecars that read.
  const fs::path game = Scratch() / "game-a";
  expect(ListVideos(game).videos.empty() && !ListVideos(game).more, "A game without the directory has no videos");
  const fs::path videos = game / kVideoDirectory;
  fs::create_directories(videos);
  expect(ListVideos(game).videos.empty() && ListVideos(game).unread.empty(), "Nor has one with an empty directory");
  const auto put = [&](const std::string& name, const std::string& created, bool with_video = true) {
    VideoSidecar sidecar = Sidecar();
    sidecar.created_utc = created;
    Spit(videos / (name + kVideoSidecarSuffix), *PrintVideoSidecar(sidecar));
    if (with_video)
      Spit(videos / name, "a video");
  };
  const std::string t0 = "2026-12-29T19:00:00Z", t1 = "2026-12-29T19:30:00Z", t2 = "2026-12-29T20:00:00Z";
  put("a-v2.mp4", t2);
  put("a-v10.mp4", t2);
  put("a-v1.mp4", t1);
  put("b.mp4", t2);
  put("c-v3.mp4", t0, false);
  put("e-vx.mp4", t2);
  put("g-v1234567890.mp4", t2);
  put("h-v123456789.mp4", t2);
  // Names that end otherwise, are shorter than an ending, or are digits alone have no version.
  put("i-v3.mov", t2);
  put("v1", t2);
  put("7.mp4", t2);
  // And a name that is a version and nothing before it has that version.
  put("-v7.mp4", t2);
  Spit(videos / (std::string("d-v1.mp4") + kVideoSidecarSuffix), "{");
  Spit(videos / "d-v1.mp4", "a video");
  Spit(videos / "f-v4.mp4", "a video without a sidecar");
  Spit(videos / "notes.txt", "a file of somebody's");
  Spit(videos / kVideoSidecarSuffix, "a file that is named as a sidecar of nothing is");
  fs::create_directory(videos / "c-v3.mp4");
  const PublishedVideos found = ListVideos(game);
  std::string order;
  for (const PublishedVideo& video : found.videos)
    order += video.file_name + ":" + std::to_string(video.version) + (video.present ? " " : "(absent) ");
  // The oldest first by the time each sidecar states, then by version, then by name. A name's version is the
  // K of its -vK.mp4, nine digits at most.
  same(
      order,
      "c-v3.mp4:3(absent) a-v1.mp4:1 7.mp4:0 b.mp4:0 e-vx.mp4:0 g-v1234567890.mp4:0 i-v3.mov:0 v1:0 a-v2.mp4:2 "
      "-v7.mp4:7 a-v10.mp4:10 h-v123456789.mp4:123456789 ",
      "the game's videos, the oldest first");
  expect(
      found.unread == std::vector<std::string>({std::string("d-v1.mp4") + kVideoSidecarSuffix}) && !found.more,
      "A sidecar that does not read is named and passed over");
  expect(found.videos[0].sidecar.created_utc == t0 && found.videos[1].sidecar.side == "home", "Each with its sidecar");
  // A directory of more sidecars than are read says so.
  const fs::path many = Scratch() / "game-b";
  fs::create_directories(many / kVideoDirectory);
  const std::string one = *PrintVideoSidecar(Sidecar());
  for (size_t i = 0; i <= kMaximumListedVideos; ++i)
    Spit(many / kVideoDirectory / ("p-v" + std::to_string(i + 1) + ".mp4" + kVideoSidecarSuffix), one);
  const PublishedVideos most = ListVideos(many);
  expect(
      most.videos.size() == kMaximumListedVideos && most.more,
      "4,096 sidecars are read, and more are said to be there");
  // Which are read is by their names, whatever order the file system lists them in: the last name is left out.
  bool last = false, before_last = false;
  for (const PublishedVideo& video : most.videos) {
    last = last || video.file_name == "p-v999.mp4";
    before_last = before_last || video.file_name == "p-v998.mp4";
  }
  expect(!last && before_last, "The sidecar whose name stands last is the one that is not read");
  expect(kMaximumListedVideos == 4096, "The limit as the document states it");
}

void StillCurrent() {
  // Whether a cut made now would write the video a sidecar is of: `video`'s own decision, asked of any video.
  // A minute of archive; play from 2 s to 30 s and from 34 s on, so the stay from 31 s lies in a stoppage for
  // its first three seconds.
  const fs::path game = NewGame();
  ShiftList list = Imported({{2000, 8000}, {14000, 20000, 0.4}, {31000, 40000, 0.9}});
  list.play = std::vector<Span>{{2000, 30000}, {34000, 60000}};
  list.play_source = "imported";
  Candidate candidate;
  candidate.start_ms = 50000;
  candidate.end_ms = 54000;
  candidate.confidence = 0.38;
  candidate.decoder = "presence";
  list.players[0].candidates = {candidate};
  SaveList(game, list);
  VideoSourceRequest request = Request(game);
  request.review = ReviewSettings{0.8, 300000};
  auto source = OpenVideoSource(request);
  expect(source.ok(), "The source opens: " + Said(source.status()));
  if (!source.ok())
    return;
  const auto say = [](StatementKind kind, int64_t start_ms, int64_t end_ms, const std::string& number = "17") {
    Statement statement;
    statement.action = 1;
    statement.kind = kind;
    statement.side = "home";
    statement.number = number;
    statement.start_ms = start_ms;
    statement.end_ms = end_ms;
    return statement;
  };
  // The list as some statements leave it.
  const auto with = [&](const std::vector<Statement>& statements) {
    Corrections corrections;
    corrections.statements = statements;
    source->effective = EffectiveShifts(source->list, corrections, kCorrect);
  };
  // The sidecar of a video cut now.
  const auto cut = [&](Inclusion inclusion, const VideoSettings& settings = Video()) {
    const auto plan = PlanPlayerVideo(*source, kPlayer, settings, inclusion);
    expect(plan.ok() && !plan->sidecar.plan_sha256.empty(), "A plan to hold a video to: " + Said(plan.status()));
    return plan.ok() ? plan->sidecar : VideoSidecar();
  };
  const auto current = [&](const VideoSidecar& sidecar,
                           const std::vector<Statement>& statements = {},
                           const VideoSettings& settings = Video()) {
    with(statements);
    const bool answer = IsCurrentCut(*source, sidecar, settings);
    with({});
    return answer;
  };
  const VideoSidecar copy = cut(Inclusion::kCertain), all = cut(Inclusion::kAll), review = cut(Inclusion::kUncertain);
  same(Clips(copy), "1@0/0 3@13000/1", "the player's video holds the two sure shifts");
  same(Ranges(copy), "0-13000@0 31000-45000@13000", "in two ranges, the second trimmed to the play");
  same(Clips(all), "1@0/0 2@11000/0 3@25000/1", "the one with the uncertain shift holds three");
  expect(review.clips.size() == 1 && review.candidates.size() == 1, "The review file: a shift and a candidate");
  expect(current(copy), "A player's video that was just cut");
  expect(current(all), "One that was cut with the uncertain shifts");
  expect(current(review), "A review file that was just cut");
  VideoSettings untrimmed = Video();
  untrimmed.trim_to_play = false;
  const VideoSidecar whole = cut(Inclusion::kCertain, untrimmed);
  expect(whole.plan_sha256 != copy.plan_sha256, "A cut without trimming is another cut");
  expect(current(whole), "And is what --no-trim would cut now");
  expect(current(whole, {}, untrimmed), "Settings that do not trim find their own cut");
  expect(!current(copy, {}, untrimmed), "And not the trimmed one, which no command would cut under them");
  expect(!current(copy, {}, Video(1000, 5000)), "A video cut with another lead-in than the settings have now");
  expect(!current(cut(Inclusion::kCertain, Video(3000, 2000))), "Or with another tail");
  VideoSidecar elsewhere = copy;
  elsewhere.archive_name = "game-a-program_output-with-audio-3.mp4";
  expect(!current(elsewhere), "A video that was cut from another archive");
  VideoSidecar others = copy;
  others.number = "71";
  expect(!current(others), "A video of a player the list does not hold");
  VideoSidecar unhashed = copy;
  unhashed.plan_sha256.clear();
  expect(!current(unhashed), "A sidecar without a plan's hash");
  // Nor is it the cut of a player with nothing to cut, whose plan has no hash either.
  expect(
      !current(
          unhashed,
          {say(StatementKind::kOffShift, 2000, 8000),
           say(StatementKind::kOffShift, 14000, 20000),
           say(StatementKind::kOffShift, 31000, 40000)}),
      "A sidecar without a hash and a player without a shift");
  // A review file is not held to what a player's video holds, nor the other way round.
  VideoSidecar copy_as_review = copy;
  copy_as_review.form = "review";
  expect(!current(copy_as_review), "The sure shifts are no review file");
  VideoSidecar review_as_copy = review;
  review_as_copy.form = "copy";
  expect(!current(review_as_copy), "And the shifts for review no player's video");

  // What a person said since.
  expect(!current(copy, {say(StatementKind::kOffShift, 31000, 40000)}), "A shift of the video was dropped");
  expect(!current(copy, {say(StatementKind::kOn, 14000, 20000)}), "A shift the video lacks was confirmed");
  expect(current(all, {say(StatementKind::kOn, 14000, 20000)}), "The video with every shift is then the cut");
  expect(!current(copy, {say(StatementKind::kOffSpan, 9000, 11000)}), "Time one of its ranges shows was removed");
  expect(current(copy, {say(StatementKind::kOffSpan, 20000, 25000)}), "Time no range shows was removed");
  expect(!current(copy, {say(StatementKind::kOffSpan, 12999, 13900)}), "A millisecond of a range's last picture");
  expect(current(copy, {say(StatementKind::kOffSpan, 13000, 13900)}), "Time that begins where a range ends");
  // Off-time over a whole shift takes it out of the list, so the shifts after it have other numbers and the
  // video other chapters.
  expect(!current(copy, {say(StatementKind::kOffSpan, 13000, 20000)}), "Time that holds a shift the video lacks");
  expect(current(copy, {say(StatementKind::kOffShift, 2000, 8000, "8")}), "A word of another player");
  expect(!current(copy, {say(StatementKind::kOn, 46000, 52000)}), "A shift a person added");
  // A stay that grows where no play is cuts to the same video: the three seconds before the puck drops.
  expect(
      current(copy, {say(StatementKind::kOn, 30000, 31000)}),
      "A stay that begins a second earlier, in the stoppage, is the same cut");
  expect(!current(whole, {say(StatementKind::kOn, 30000, 31000)}), "Which a cut without trimming is not");
  expect(!current(copy, {say(StatementKind::kOn, 40000, 41000)}), "One that ends a second later, in play, is another");

  // A video that is cut beside time a person removed is current as soon as it is cut: its range ends with
  // the last picture that begins before that time, which is on the screen a little into it.
  const std::vector<Statement> left_early = {say(StatementKind::kOffSpan, 37990, 45000)};
  with(left_early);
  const VideoSidecar after = cut(Inclusion::kCertain);
  with({});
  same(Ranges(after), "0-13000@0 31000-38000@13000", "the cut beside the off-time ends on a whole picture");
  expect(current(after, left_early), "And is the cut of now");
  expect(!current(after), "Without the statement it is not");
  expect(!current(copy, left_early), "Nor is the first video with it");

  // A review file: the shifts for review and the open candidates.
  expect(!current(review, {say(StatementKind::kOn, 50000, 54000)}), "After the candidate was taken");
  expect(!current(review, {say(StatementKind::kOffSpan, 50000, 54000)}), "After it was refused");
  expect(!current(review, {say(StatementKind::kOn, 14000, 20000)}), "After its shift was confirmed");
  expect(!current(review, {say(StatementKind::kOffSpan, 56000, 58000)}), "After time in its tail was removed");
  expect(current(review, {say(StatementKind::kOffSpan, 26000, 28000)}), "A word of other time leaves it");
  source->review = ReviewSettings{0.95, 300000};
  expect(!current(review), "Under a higher bar a review file holds more");
  expect(current(copy), "Which a player's video does not read");
}
} // namespace

int main() {
  // A test that hangs is a failure, not a timeout.
  ::alarm(120);
  Names();
  Sidecars();
  Sources();
  Plans();
  Fitted();
  OffTime();
  Exports();
  Versions();
  Stops();
  Refusals();
  Looks();
  FirstState();
  ReviewFiles();
  GameVideos();
  StillCurrent();
  if (ok)
    std::cout << "shift_videos_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
