// What the AMD start-up reads of the scoreboard's own camera before the game is claimed
// (ScoreboardCameraLaunch.h): whether a launch has one; the recorded camera as both programs read it, its
// length by its chapters' headers and its offset; each refusal of that reader, in its words; a live camera,
// by name; the cropper's own read of the filter, for a sharpening the AMD launcher's resolver admits and the
// cropper cannot read; a recording that has ended before the launch's start, to the nanosecond; a camera
// behind a calibration; and that no reading makes or writes anything.
//
// The game is the launch readings' own, of files that hold nothing. The camera's recordings are this
// test's, a few frames of one colour made with ffmpeg on the CPU: their headers are read, and no codec is
// opened. No GPU is asked.
//
//   ScoreboardCameraLaunchTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, unit 31i.
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "hstream/src/libs/media/TestMp4.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardCameraLaunch.h"

namespace {
using namespace launch_test;

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kApplications[] = "a launch the application refuses once the game is claimed: ";
constexpr char kLive[] =
    "what the one application does not play yet: a live scoreboard camera (rink.scoreboard.camera.uri); the "
    "application's game is a recorded one";
constexpr char kBehind[] =
    "a scoreboard from its own camera behind a calibration, with an archive or a preview on the launch "
    "(rink.scoreboard.camera.enabled)";
constexpr char kBehindAlone[] =
    "a scoreboard from its own camera behind a calibration (rink.scoreboard.camera.enabled): no launch of the "
    "one application has played a scoreboard's camera behind a calibration";
constexpr char kBehindAViewEdit[] =
    "a scoreboard from its own camera behind a view framed again (rink.scoreboard.camera.enabled): no launch of "
    "the one application has played a scoreboard's camera behind a view edit";
constexpr char kFilter[] = "Independent scoreboard requires bilinear sampling without sharpening";
constexpr char kUnread[] = "Invalid scoreboard camera configuration: ";
constexpr int64_t kSecond = 1000000000;

Tree tree;
// The test's recordings, outside the game: two seconds and one second of 640 by 320, and one of another size.
fs::path two_seconds, one_second, smaller;

void Record(const fs::path& path, const char* size, const char* seconds) {
  hm::media::test::Ffmpeg(
      {"-y",
       "-f",
       "lavfi",
       "-i",
       std::string("color=c=0x2010A0:s=") + size + ":r=30:d=" + seconds,
       "-c:v",
       "libx264",
       "-pix_fmt",
       "yuv420p",
       path.string()});
}

// A recorded camera's settings as its dialog saves them: these files, the crop over the whole picture.
YAML::Node Camera(const std::vector<fs::path>& files) {
  YAML::Node camera;
  camera["enabled"] = true;
  camera["files"] = YAML::Node(YAML::NodeType::Sequence);
  for (const fs::path& file : files)
    camera["files"].push_back(file.string());
  camera["source_dimensions"] = YAML::Load("[640, 320]");
  camera["polygon"] = YAML::Load("[[0, 0], [638, 0], [638, 319], [0, 319]]");
  camera["start_offset"] = "00:00:00.0000";
  return camera;
}

// A launch of the test's game with these camera settings by its overlay, and these options.
amd::ProgramLaunch With(const YAML::Node& camera, const std::vector<std::string>& options = {}) {
  static int count = 0;
  const fs::path overlay = tree.root / ("camera-" + std::to_string(++count) + ".yaml");
  YAML::Node document;
  document["rink"]["scoreboard"]["camera"] = camera;
  Write(overlay, document);
  return Resolved(options, overlay);
}

std::string Asked(const YAML::Node& camera, const amd::CameraLine& line = {}) {
  return Text(amd::ScoreboardCameraNotOpened(With(camera), line));
}

void NoCamera() {
  const auto launch = Resolved();
  Expect(!amd::HasScoreboardCamera(launch.configuration), "the test's game has no camera in use");
  Expect(!amd::ScoreboardCameraNotOpened(launch, {}), "a launch with no camera in use is asked nothing");
  Expect(!amd::LiveCameraNotPlayed(launch), "a launch with no camera in use has no live one");
  // A camera that is switched off is none, whatever else its settings say; a calibration under outputs
  // asks nothing of it either.
  YAML::Node off = Camera({tree.root / "nowhere.mp4"});
  off["enabled"] = false;
  Expect(!amd::HasScoreboardCamera(With(off).configuration), "a camera that is switched off");
  Expect(Asked(off, {true, true, {}}) == "it is opened", "a camera that is switched off is asked nothing: " + Asked(off));
  Expect(Asked(off, {true, true, {}, true}) == "it is opened", "nor behind a view framed again");
  // A switch that does not read is no camera here: the launcher's resolvers refuse it.
  YAML::Node odd = Camera({two_seconds});
  odd["enabled"] = "perhaps";
  Expect(!amd::HasScoreboardCamera(With(odd).configuration), "a switch that does not read is no camera here");
}

void TheCamera() {
  const auto launch = With(Camera({two_seconds}));
  Expect(amd::HasScoreboardCamera(launch.configuration), "a camera in use");
  const auto camera = amd::ReadScoreboardCamera(launch);
  Expect(camera.ok(), "a recorded camera reads: " + camera.status().ToString());
  if (camera.ok()) {
    Expect(
        camera->length_ns > 19 * kSecond / 10 && camera->length_ns < 21 * kSecond / 10,
        "the recording's length by its header: " + std::to_string(camera->length_ns));
    Expect(camera->start_offset_ns == 0, "an offset of nought: " + std::to_string(camera->start_offset_ns));
  }
  Expect(Asked(Camera({two_seconds})) == "it is opened", "a recorded camera is opened: " + Asked(Camera({two_seconds})));
  // Two chapters: their lengths added up.
  const auto both = amd::ReadScoreboardCamera(With(Camera({two_seconds, one_second})));
  Expect(
      both.ok() && camera.ok() && both->length_ns > camera->length_ns + 9 * kSecond / 10 &&
          both->length_ns < camera->length_ns + 11 * kSecond / 10,
      "two chapters' lengths are added up: " + both.status().ToString());
  // The offset, each way: a positive one skips into the recording, a negative one delays it.
  YAML::Node later = Camera({two_seconds});
  later["start_offset"] = "00:00:01.5000";
  const auto skipped = amd::ReadScoreboardCamera(With(later));
  Expect(skipped.ok() && skipped->start_offset_ns == 15 * kSecond / 10, "an offset that skips into the recording");
  later["start_offset"] = "-00:00:59.0000";
  const auto delayed = amd::ReadScoreboardCamera(With(later));
  Expect(delayed.ok() && delayed->start_offset_ns == -59 * kSecond, "an offset that delays the recording");
  // A file named from the game's directory.
  YAML::Node relative = Camera({"cam3/board.mp4"});
  Expect(Asked(relative) == "it is opened", "a file named from the game's directory: " + Asked(relative));
}

void TheReadersRefusals() {
  const auto refused = [](const YAML::Node& camera, const std::string& sentence, const char* what) {
    Expect(Asked(camera) == kLaunchers + sentence, std::string(what) + ": " + Asked(camera));
  };
  refused(Camera({tree.root / "nowhere.mp4"}), "Cannot resolve a scoreboard recording", "a file that is not there");
  refused(
      Camera({tree.root}), "MP4 source is not a local regular file: " + tree.root.string(),
      "a directory in a file's place");
  const fs::path text = tree.root / "notes.mp4";
  std::ofstream(text) << "no recording\n";
  const std::string unread = Asked(Camera({text}));
  Expect(
      unread.rfind(std::string(kLaunchers) + "Cannot read MP4 metadata: " + text.string(), 0) == 0 ||
          unread.rfind(std::string(kLaunchers) + "MP4 ", 0) == 0,
      "a file that is no recording of the kind: " + unread);
  refused(Camera({smaller}), "Scoreboard recording dimensions changed; select its region again", "another size");
  refused(Camera({fs::path()}), "Scoreboard camera path is empty", "an empty path");
  refused(Camera({}), "Select exactly one recorded or live scoreboard source", "no file and no address");
  YAML::Node camera = Camera({two_seconds});
  camera["polygon"] = YAML::Load("[[0, 0], [700, 0], [700, 319], [0, 319]]");
  refused(camera, "Scoreboard camera polygon lies outside the source", "a crop outside its source");
  camera = Camera({two_seconds});
  camera.remove("polygon");
  refused(camera, "Scoreboard camera requires source_dimensions and its four-point polygon", "no crop");
  camera = Camera({two_seconds});
  camera["start_offset"] = "5";
  refused(camera, "Scoreboard start offset requires signed HH:MM:SS.ssss", "an offset that does not read");
  camera = Camera({two_seconds});
  camera["queue_frames"] = 0;
  refused(camera, "Invalid scoreboard camera queue bounds or deadlines", "a queue of no frame");
  // The first chapter that is refused is: a missing one behind a good one.
  refused(
      Camera({two_seconds, tree.root / "nowhere.mp4"}), "Cannot resolve a scoreboard recording",
      "a chapter that is not there");
}

void ALiveCamera() {
  YAML::Node live = Camera({});
  live["uri"] = "rtsp://127.0.0.1/scoreboard";
  live["codec"] = "h264";
  Expect(Asked(live) == kLive, "a live camera: " + Asked(live));
  Expect(Text(amd::LiveCameraNotPlayed(With(live))) == kLive, "a live camera, asked alone");
  // An address beside files is a live camera all the same: no file is read.
  YAML::Node both = Camera({tree.root / "nowhere.mp4"});
  both["uri"] = "rtsp://127.0.0.1/scoreboard";
  Expect(Asked(both) == kLive, "an address beside files: " + Asked(both));
  Expect(!amd::LiveCameraNotPlayed(With(Camera({two_seconds}))), "a recorded camera is no live one");
}

void TheCroppersRead() {
  const YAML::Node camera = Camera({two_seconds});
  const auto read = [&](const std::vector<std::string>& options) {
    return Text(amd::CropperRefusesTheCamera(With(camera, options)));
  };
  Expect(read({}) == "it is opened", "the baseline's filter and sharpening: " + read({}));
  for (const char* nought : {"0", "0.0", "-0", "0e0", "0.", ".0"})
    Expect(
        read({std::string("rink.scoreboard.sharpen_amount=") + nought}) == "it is opened",
        std::string("a sharpening of nought, spelled ") + nought + ": " +
            read({std::string("rink.scoreboard.sharpen_amount=") + nought}));
  Expect(read({"rink.scoreboard.sharpen_amount=0.5"}) == kFilter, "a sharpening: " + read({"rink.scoreboard.sharpen_amount=0.5"}));
  Expect(read({"rink.scoreboard.resize_filter=bicubic"}) == kFilter, "another filter");
  // What the AMD launcher's resolver reads as nought and the cropper cannot read as a number.
  const std::string hexadecimal = read({"rink.scoreboard.sharpen_amount=0x0"});
  Expect(hexadecimal.rfind(kUnread, 0) == 0, "a sharpening the cropper cannot read: " + hexadecimal);
  const std::string whole =
      Text(amd::ScoreboardCameraNotOpened(With(camera, {"rink.scoreboard.sharpen_amount=0x0"}), {}));
  Expect(whole == kApplications + hexadecimal, "the cropper's words for a launch: " + whole);
}

void TheRecordingsEnd() {
  const auto ends = [](int64_t length, int64_t offset, uint64_t start) {
    return Text(amd::RecordingEndedBeforeTheStart({length, offset}, start));
  };
  const std::string sentence =
      "a launch that would end at its first picture: the scoreboard camera's recording is 4.000 s long, and the "
      "launch starts 4.000 s into it (No scoreboard frame covers the requested output time)";
  Expect(ends(4 * kSecond, 0, 4 * kSecond - 1) == "it is opened", "a start one nanosecond before the end");
  Expect(ends(4 * kSecond, 0, 4 * kSecond) == sentence, "a start at the recording's end: " + ends(4 * kSecond, 0, 4 * kSecond));
  Expect(ends(4 * kSecond, 0, 0) == "it is opened", "a start at the recording's first frame");
  // The cases' own offset: the game's sixtieth second is the recording's second.
  Expect(ends(4 * kSecond, -59 * kSecond, 60 * kSecond) == "it is opened", "a start inside a delayed recording");
  Expect(
      ends(4 * kSecond, -59 * kSecond, 63 * kSecond - 1) == "it is opened",
      "a start one nanosecond before a delayed recording's end");
  Expect(ends(4 * kSecond, -59 * kSecond, 63 * kSecond) == sentence, "a start at a delayed recording's end");
  // A recording that has not begun at the start plays later in the run.
  Expect(ends(4 * kSecond, -59 * kSecond, 10 * kSecond) == "it is opened", "a start before the recording begins");
  Expect(
      ends(4 * kSecond, 5 * kSecond, 0) ==
          "a launch that would end at its first picture: the scoreboard camera's recording is 4.000 s long, and the "
          "launch starts 5.000 s into it (No scoreboard frame covers the requested output time)",
      "an offset that skips past the recording: " + ends(4 * kSecond, 5 * kSecond, 0));
  Expect(ends(4 * kSecond, 0, UINT64_MAX) == "it is opened", "a start no clock holds is not this question's");
  // The whole question: the line's start, and the settings' own where the line names none.
  const YAML::Node camera = Camera({two_seconds});
  Expect(Asked(camera, {false, false, uint64_t(1 * kSecond)}) == "it is opened", "a start inside the recording");
  const std::string past = Asked(camera, {false, false, uint64_t(3 * kSecond)});
  Expect(
      past.rfind("a launch that would end at its first picture: the scoreboard camera's recording is ", 0) == 0 &&
          past.find(", and the launch starts 3.000 s into it") != std::string::npos,
      "a line's start past the recording: " + past);
  const std::string saved =
      Text(amd::ScoreboardCameraNotOpened(With(camera, {"playback.start_seconds=5"}), {}));
  Expect(
      saved.find(", and the launch starts 5.000 s into it") != std::string::npos,
      "the settings' start past the recording: " + saved);
  Expect(
      Text(amd::ScoreboardCameraNotOpened(With(camera, {"playback.start_seconds=5"}), {false, false, uint64_t(0)})) ==
          "it is opened",
      "the line's start comes before the settings'");
}

// The plan of the drawn board, which the cropper makes at its first picture: asked before the claim with the
// library's own functions. Program is 3840 by 2160 here, with the baseline's sizes of a board.
void TheBoardsPlan() {
  const std::string placed =
      "a launch that would end at its first picture: the scoreboard camera's board cannot be "
      "placed in Program's picture (";
  const std::string smallest = "rink.scoreboard.scoreboard_scale=0.1";
  // A real board, twice as wide as high, at the smallest scale the desktop offers: its plan is made.
  const YAML::Node real = Camera({two_seconds});
  Expect(!amd::CameraPlanNotMade(With(real, {smallest})), "a board twice as wide as high at the smallest scale");
  Expect(
      Text(amd::ScoreboardCameraNotOpened(With(real, {smallest}), {})) == "it is opened", "and its launch is opened");
  // A crop twenty times as wide as high at that scale: the aspect-adjusted height falls under two pixels.
  YAML::Node flat = Camera({two_seconds});
  flat["polygon"] = YAML::Load("[[0, 0], [638, 0], [638, 31], [0, 31]]");
  const std::string thin = Text(amd::ScoreboardCameraNotOpened(With(flat, {smallest}), {}));
  Expect(
      thin.rfind(placed + "Scoreboard aspect-adjusted ", 0) == 0 && thin.find("exceeds output") != std::string::npos,
      "a crop twenty times as wide as high at the smallest scale: " + thin);
  Expect(!amd::CameraPlanNotMade(With(flat)), "the same crop at the baseline's scale is placed");
  // A board four times as wide as high, eight pixels wide.
  YAML::Node wide = Camera({two_seconds});
  wide["polygon"] = YAML::Load("[[0, 0], [638, 0], [638, 159], [0, 159]]");
  const std::string narrow =
      Text(amd::ScoreboardCameraNotOpened(With(wide, {"rink.scoreboard.projected_width=8"}), {}));
  Expect(
      narrow.rfind(placed + "Scoreboard aspect-adjusted ", 0) == 0 &&
          narrow.find("exceeds output") != std::string::npos,
      "a board four times as wide as high, eight pixels wide: " + narrow);
  // A board that is not drawn has no plan.
  Expect(
      !amd::CameraPlanNotMade(With(flat, {smallest, "pipeline.hmplaycropper.show-scoreboard=0"})),
      "a board that is not drawn is asked no plan");
}

void BehindACalibration() {
  const YAML::Node camera = Camera({two_seconds});
  // No launch has played a camera behind a calibration: refused on every set of sinks, under an output in the
  // sentence of a calibration under outputs.
  Expect(
      Asked(camera, {true, false, {}}) == kBehindAlone,
      "behind a calibration, into the sink that discards: " + Asked(camera, {true, false, {}}));
  Expect(Asked(camera, {true, true, {}}) == kBehind, "behind a calibration, under an output: " + Asked(camera, {true, true, {}}));
  Expect(Asked(camera, {false, true, {}}) == "it is opened", "under an output, with no calibration");
  // The line's own refusal comes before the camera is read.
  Expect(
      Asked(Camera({tree.root / "nowhere.mp4"}), {true, true, {}}) == kBehind,
      "behind a calibration under an output, a camera that would not read");
  Expect(
      Asked(Camera({tree.root / "nowhere.mp4"}), {true, false, {}}) == kBehindAlone,
      "behind a calibration into the sink that discards, a camera that would not read");
  // Behind a view framed again (unit 30g) no launch has played a camera: refused on every set of sinks, in a
  // sentence of its own, which is said ahead of the calibration's; the start-up sees a view edit calibrate.
  const std::string reframed = Asked(camera, {true, false, {}, true});
  Expect(reframed == kBehindAViewEdit, "behind a view framed again, into the sink that discards: " + reframed);
  Expect(Asked(camera, {true, true, {}, true}) == kBehindAViewEdit, "behind a view framed again, under an output");
  Expect(
      Asked(Camera({tree.root / "nowhere.mp4"}), {true, false, {}, true}) == kBehindAViewEdit,
      "behind a view framed again, a camera that would not read");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "ScoreboardCameraLaunchTest BASELINE APPLICATION CAMERA INFERENCE" << std::endl;
    return 2;
  }
  tree = MakeTree("camera-launch", argv + 1);
  two_seconds = tree.root / "two.mp4";
  one_second = tree.root / "one.mp4";
  smaller = tree.root / "smaller.mp4";
  try {
    Record(two_seconds, "640x320", "2");
    Record(one_second, "640x320", "1");
    Record(smaller, "320x160", "1");
  } catch (const std::exception& error) {
    std::cout << "FAILED: the test's recordings: " << error.what() << std::endl;
    return 1;
  }
  fs::create_directories(tree.game / "cam3");
  fs::copy_file(one_second, tree.game / "cam3" / "board.mp4");
  const std::string before = Listing(tree.games);

  NoCamera();
  TheCamera();
  TheReadersRefusals();
  ALiveCamera();
  TheCroppersRead();
  TheRecordingsEnd();
  TheBoardsPlan();
  BehindACalibration();

  Expect(Listing(tree.games) == before, "no reading made, removed or wrote a file of the game");
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
