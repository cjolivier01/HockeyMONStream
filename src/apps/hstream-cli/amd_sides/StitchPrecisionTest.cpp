// The precision a launch stitches at and what the AMD start-up does with it (StitchPrecision.h), on a game of
// the test's own: the mode over the launch's layers, the cameras' own depth for `auto`, the stitched archive
// at eight bits, and the frame a rink mask keeps, in both directions. The chapters are made with ffmpeg and
// the kept frames with the stitching library's own writer; nothing is launched and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 30k.
#include <algorithm>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/KeptFrameFormat.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/StitchPrecision.h"
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

namespace {
using namespace launch_test;

const char kPrecision[] = "pipeline.hmstitcher.properties.high-bit-depth";
const char kArchiveWords[] = "a stitched archive from a panorama that is not the stitcher's ten-bit one (";
const char kAgain[] = "making the rink mask again at another precision: ";

// A line of Program into the sinks named, and of the panorama alone.
amd::CalibratingLine Program(std::set<std::string> sinks = {"FAKE"}) {
  amd::CalibratingLine line;
  line.sinks = std::move(sinks);
  return line;
}
amd::CalibratingLine Panorama(bool with_mask = false) {
  amd::CalibratingLine line = Program();
  line.calibration_only = true;
  line.with_mask = with_mask;
  return line;
}

bool Says(const std::optional<std::string>& refused, const std::string& words) {
  return refused && refused->find(words) != std::string::npos;
}

// A chapter with a video track of eight or of ten bits, made with ffmpeg: H.264, whose header states its
// depth, or another codec, whose header states none.
void Chapter(const fs::path& file, bool ten_bits, const char* codec = "libx264") {
  // A new file each time: the header's reader remembers a chapter by its file's identity.
  std::error_code ignored;
  fs::remove(file, ignored);
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=c=gray:s=64x64:r=25:d=0.2",
       "-c:v",
       codec,
       "-pix_fmt",
       ten_bits ? "yuv420p10le" : "yuv420p",
       "-y",
       file.string()});
}

// A frame kept for the game's rink mask, published with the stitching library's own writer; its name.
std::string KeptFrame(const Tree& tree, const std::string& format) {
  hm::stitching::RinkMaskInputDescription description;
  description.width = 4;
  description.height = 2;
  description.format = format;
  description.hugin_generation = "generation-" + format;
  description.hugin_fingerprint = std::string(64, 'a');
  description.frame.selection = "-00:00:01";
  description.frame.recording_time_ns = 1000;
  description.frame.sources[0] = {tree.game / "left.mp4", 0.1};
  description.frame.sources[1] = {tree.game / "right.mp4", 0.1};
  const auto kept = hm::stitching::PublishRinkMaskInput(
      tree.game, description, {1 << 20, 1 << 20}, [](uint32_t, uint32_t count, void* pixels, size_t row_bytes) {
        std::fill_n(static_cast<unsigned char*>(pixels), size_t(count) * row_bytes, 0);
        return absl::OkStatus();
      });
  if (!kept.ok()) {
    std::cout << "FAILED: the test's kept frame is published: " << kept.status().ToString() << std::endl;
    std::exit(1);
  }
  return kept->id;
}

// The game's settings with a kept frame named for its mask of a selected time (or with none, for an empty
// name), and a change.
void Save(const Tree& tree, const std::string& kept, const std::function<void(YAML::Node&)>& change = {}) {
  YAML::Node settings = YAML::Clone(tree.saved);
  settings["rink"]["mask_frame"] = YAML::Load(
      "{selection: '-00:00:01', recording_time_ns: 1000, sources: [{video: left.mp4, seconds: 0.1}, "
      "{video: right.mp4, seconds: 0.1}]}");
  if (!kept.empty())
    settings["rink"]["mask_frame"]["input_id"] = kept;
  if (change)
    change(settings);
  Write(tree.settings, settings);
}

std::function<void(YAML::Node&)> Box(bool on) {
  return [on](YAML::Node& settings) { settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = on; };
}

// The two cameras' chapters, each of eight bits or of ten.
void Cameras(const Tree& tree, bool left_ten, bool right_ten) {
  Chapter(tree.game / "left.mp4", left_ten);
  Chapter(tree.game / "right.mp4", right_ten);
}

void TheMode(const Tree& tree) {
  const auto read = [](const std::vector<std::string>& options = {}) {
    return amd::PrecisionOfTheLaunch(Resolved(options));
  };
  const auto agrees = [](const std::vector<std::string>& options = {}) {
    const auto launch = Resolved(options);
    const auto mine = amd::PrecisionOfTheLaunch(launch);
    const auto theirs = amd::ResolveStitchPrecisionMode(launch.Restored().values, launch.Restored().ranks);
    return mine.ok() == theirs.has_value() && (!mine.ok() || mine->mode == *theirs);
  };
  // The baseline's `auto` is the cameras' own: ten bits where every chapter's header says ten or more.
  Save(tree, "");
  Cameras(tree, true, true);
  auto precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kAuto && precision->ten_bits &&
          *precision->ten_bits && precision->chapters == 2 && precision->least_depth == 10,
      "ten-bit cameras under the baseline's `auto` stitch at ten bits");
  Expect(precision.ok() && precision->key == kPrecision && precision->value == "auto", "by the baseline's own key");
  Expect(agrees(), "the mode is the one unit 30h's reader gives");
  Cameras(tree, false, false);
  precision = read();
  Expect(
      precision.ok() && precision->ten_bits && !*precision->ten_bits && precision->least_depth == 8,
      "eight-bit cameras under `auto` stitch at eight");
  Cameras(tree, true, false);
  precision = read();
  Expect(precision.ok() && precision->ten_bits && !*precision->ten_bits, "one eight-bit camera makes it eight");
  // A chapter whose header gives no depth: the precision is not known here.
  Chapter(tree.game / "right.mp4", false, "mpeg4");
  precision = read();
  Expect(
      precision.ok() && !precision->ten_bits && precision->unknown.find("right.mp4") != std::string::npos,
      "a chapter whose header gives no depth leaves `auto` unknown, by the file's name: " +
          (precision.ok() ? precision->unknown : std::string(precision.status().message())));
  // A forced mode reads no chapter: the box off as the desktop's Save Preset writes it, a boolean under the
  // stitcher's key.
  Save(tree, "", Box(false));
  precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kOff && precision->ten_bits &&
          !*precision->ten_bits && precision->chapters == 0,
      "a game saved with the box off stitches at eight bits, and no chapter is read");
  Expect(agrees(), "the mode is the one unit 30h's reader gives, the box off");
  Save(tree, "", Box(true));
  precision = read();
  Expect(precision.ok() && precision->ten_bits && *precision->ten_bits && precision->chapters == 0, "the box on: ten");
  // The controls' older key in the game outranks the baseline's `auto`.
  Save(tree, "", [](YAML::Node& settings) { settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = 0; });
  precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kOff &&
          precision->key == amd::kStitchPrecisionOfTheControls,
      "the controls' saved key forces the mode");
  Expect(agrees(), "the mode is the one unit 30h's reader gives, the controls' key");
  // The two keys in one layer, the game's, with two modes: the stitcher's own is taken, as the configurator
  // takes it (the tie is decided in one place, WindowLine.h's ChooseStitchPrecision, which this reader asks).
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = false;
    settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = 1;
  });
  precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kOff && precision->key == kPrecision &&
          precision->value == "false",
      "two keys of one layer, the stitcher's off and the controls' on: the stitcher's own, eight bits");
  Expect(agrees(), "the mode is the one unit 30h's reader gives, two keys of one layer");
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = true;
    settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = 0;
  });
  precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kOn && precision->key == kPrecision,
      "two keys of one layer, the stitcher's on and the controls' off: the stitcher's own, ten bits");
  Expect(agrees(), "the mode is the one unit 30h's reader gives, two keys of one layer the other way");
  // A key that holds nothing is no candidate beside the other.
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = YAML::Node(YAML::NodeType::Null);
    settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = 0;
  });
  precision = read();
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kOff &&
          precision->key == amd::kStitchPrecisionOfTheControls,
      "a stitcher's key that holds nothing beside the controls' key: the controls' key");
  Expect(agrees(), "the mode is the one unit 30h's reader gives, a key that holds nothing");
  // The line's own word is above the game's.
  Save(tree, "", Box(false));
  precision = read({std::string(kPrecision) + "=1"});
  Expect(precision.ok() && precision->ten_bits && *precision->ten_bits, "the line's 1 over a game saved off: ten bits");
  precision = read({std::string(kPrecision) + "=auto"});
  Expect(
      precision.ok() && precision->mode == amd::StitchPrecisionMode::kAuto, "the line's `auto` over a game saved off");
  // A value that names no mode, in the configurator's words.
  Save(tree, "", [](YAML::Node& settings) { settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = 2; });
  precision = read();
  Expect(
      !precision.ok() &&
          precision.status().message() == std::string(kPrecision) + " must be auto, true, false, 1, or 0",
      "a value that names no mode: " + std::string(precision.status().message()));
  Expect(agrees(), "and unit 30h's reader gives none for it");
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"]["on"] = true;
  });
  precision = read();
  Expect(
      !precision.ok() && precision.status().message() == std::string(kPrecision) + " must be auto or a boolean",
      "a value that is no scalar: " + std::string(precision.status().message()));
  // A game that saves no cameras: `auto` is not known here.
  Save(tree, "", [](YAML::Node& settings) { settings["game"].remove("videos"); });
  precision = read();
  Expect(
      precision.ok() && !precision->ten_bits && precision->unknown.find("saves no cameras") != std::string::npos,
      "a game that saves no cameras leaves `auto` unknown");
}

void TheKeptFrame(const Tree& tree) {
  // What the start-up is told, and what the seen calibration holds afterwards.
  struct Told {
    std::optional<std::string> refused;
    amd::SeenCalibration seen;
  };
  const auto asked = [](const amd::CalibratingLine& line = Program(),
                        const std::vector<std::string>& options = {},
                        amd::SeenCalibration seen = {}) {
    Told told{std::nullopt, seen};
    told.refused = amd::PrecisionNotPlayed(Resolved(options), line, &told.seen);
    return told;
  };
  Cameras(tree, true, true);
  const std::string ten = KeptFrame(tree, amd::kKeptAtTenBits), eight = KeptFrame(tree, amd::kKeptAtEightBits);

  // TEN BITS AS IT WAS: ten-bit cameras under `auto` over a ten-bit frame.
  Save(tree, ten);
  Told told = asked();
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "ten-bit cameras over a ten-bit frame: opened, nothing seen: " + Text(told.refused));

  // THE GAME THE LAUNCHER CALIBRATED: eight-bit cameras under `auto` over a ten-bit frame.
  Cameras(tree, false, false);
  told = asked();
  Expect(!told.refused, "eight-bit cameras over a ten-bit frame are not refused: " + Text(told.refused));
  Expect(
      told.seen.masks && !told.seen.solves && !told.seen.in_its_own_graph && told.seen.Calibrates(),
      "the launch is seen to make its rink mask, in passes of their own");
  Expect(
      told.seen.why ==
          "the saved rink mask keeps its frame at ten bits (half4-bits) and the launch stitches at eight bits "
          "(pipeline.hmstitcher.properties.high-bit-depth=auto, the cameras' own precision)",
      "and why says the frame's format and the launch's precision: " + told.seen.why);
  // A completion a desktop asks for is seen as a calibration in the launch's own graph; a mask of a selected
  // time is made in passes of their own, and the launch is seen so from here.
  amd::SeenCalibration completion;
  completion.in_its_own_graph = true;
  completion.why = "a completion the environment asks for";
  told = asked(Program(), {}, completion);
  Expect(
      !told.refused && told.seen.masks && !told.seen.in_its_own_graph &&
          told.seen.why.find("half4-bits") != std::string::npos,
      "under a completion the mask is made in passes of their own: " + told.seen.why);
  // The same frame under eight bits by the game's own box, with ten-bit cameras: no chapter decides.
  Cameras(tree, true, true);
  Save(tree, ten, Box(false));
  told = asked();
  Expect(
      !told.refused && told.seen.masks, "the box off over a ten-bit frame: the mask is made again: " + told.seen.why);
  Expect(
      told.seen.why ==
          "the saved rink mask keeps its frame at ten bits (half4-bits) and the launch stitches at eight bits "
          "(pipeline.hmstitcher.properties.high-bit-depth=false)",
      "and why names the game's own key: " + told.seen.why);
  // The line's own word at the mode the game is saved with is the line without it: seen alike.
  const std::vector<std::string> off{std::string(kPrecision) + "=0"};
  Expect(!amd::LaunchMovesTheStitchPrecision(Resolved(off)), "the line's 0 over a game saved off moves no mode");
  told = asked(Program(), off);
  Expect(!told.refused && told.seen.masks, "the line's 0 over a game saved off and a ten-bit frame: seen alike");
  // The line's own word that MOVES the mode is the window's rule's: that rule refuses the launch for the
  // same frame, by name, and nothing is seen here.
  Save(tree, ten);
  Expect(amd::LaunchMovesTheStitchPrecision(Resolved(off)), "the line's 0 over a game saved `auto` moves the mode");
  told = asked(Program(), off);
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "the line's 0 that moves the mode is not seen here: " + Text(told.refused) + " " + told.seen.why);
  Expect(
      Says(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), Program()), kAgain) &&
          Says(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), Program()), "at ten bits (half4-bits)"),
      "and the window's rule refuses it for the kept frame: " +
          Text(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), Program())));

  // THE OTHER WAY: ten bits over a frame kept at eight.
  Save(tree, eight);
  told = asked();
  Expect(
      !told.refused && told.seen.masks && !told.seen.in_its_own_graph &&
          told.seen.why ==
              "the saved rink mask keeps its frame at eight bits (rgba8) and the launch stitches at ten bits "
              "(pipeline.hmstitcher.properties.high-bit-depth=auto, the cameras' own precision)",
      "ten-bit cameras over an eight-bit frame: the mask is made again: " + told.seen.why);
  // Eight over eight: as it was.
  Save(tree, eight, Box(false));
  told = asked();
  Expect(!told.refused && !told.seen.Calibrates(), "eight bits over an eight-bit frame: opened, nothing seen");
  // A launch that is seen to complete and whose frame is of its precision is left as seen.
  told = asked(Program(), {}, completion);
  Expect(
      !told.refused && !told.seen.masks && told.seen.in_its_own_graph &&
          told.seen.why == "a completion the environment asks for",
      "a completion over a frame of the launch's precision is left as seen");

  // WHERE NOTHING IS COMPARED: the panorama's line without its mask; a mask of the first frame; a game that
  // names no kept frame.
  Save(tree, ten, Box(false));
  told = asked(Panorama());
  Expect(!told.refused && !told.seen.Calibrates(), "the panorama's line makes no mask: nothing seen");
  told = asked(Panorama(true));
  Expect(!told.refused && told.seen.masks, "the panorama's line with its mask: the mask is made again");
  Save(tree, ten, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = false;
    settings["stitching"]["rink_mask_frame_time"] = "auto";
  });
  told = asked();
  Expect(!told.refused && !told.seen.Calibrates(), "a mask of the first frame keeps no frame to compare");
  Save(tree, "", Box(false));
  told = asked();
  Expect(!told.refused && !told.seen.Calibrates(), "a game that names no kept frame: nothing seen");

  // A PLAYER SCAN'S LINE makes no mask, and the configurator reads no kept frame for it: it is not asked the
  // frame here, and scans at the launch's precision. The window's rule holds a scan's own word of the
  // precision to the kept frame as it holds Program's, as it did before this unit.
  Save(tree, ten, Box(false));
  amd::CalibratingLine scan = Program();
  scan.scan = true;
  Expect(scan.MakesMask(), "a scan's line is Program's, which makes a mask where it is no scan's");
  told = asked();
  Expect(told.seen.masks, "Program's line at eight bits over a ten-bit frame makes its mask again");
  told = asked(scan);
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "a scan at eight bits over a ten-bit frame: opened, nothing seen: " + Text(told.refused) + " " + told.seen.why);
  Save(tree, ten);
  Expect(
      Says(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), Program()), "at ten bits (half4-bits)") &&
          amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), scan) ==
              amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), Program()),
      "the line's 0 that moves the mode over a ten-bit frame: refused by the window's rule, of a scan's line as of "
      "Program's: " +
          Text(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), scan)));

  // WHAT IS ALREADY SEEN stays as it was seen: a launch that solves, and one that makes its mask.
  Save(tree, ten, Box(false));
  amd::SeenCalibration solves;
  solves.solves = true;
  solves.why = "the line asks for it";
  told = asked(Program(), {}, solves);
  Expect(
      !told.refused && told.seen.solves && !told.seen.masks && told.seen.why == "the line asks for it",
      "a launch that solves is left as seen");
  amd::SeenCalibration masks;
  masks.masks = true;
  masks.why = "the mask is not there";
  told = asked(Program(), {}, masks);
  Expect(!told.refused && told.seen.why == "the mask is not there", "a launch that makes its mask is left as seen");

  // A KEPT FRAME OVER THE LAUNCH'S LIMITS (stitching.rink_mask_input): the configurator does not load it and
  // makes the mask again, under the same limits. Refused by name on a line at the game's own mode, whatever
  // the launch's precision; the window's rule refuses the line whose word moves the mode, in its own sentence;
  // a line that is not asked the frame is not asked its limits.
  const auto limit = [](const char* which, uint64_t bytes) {
    return [which, bytes](YAML::Node& settings) { settings["stitching"]["rink_mask_input"][which] = bytes; };
  };
  const std::string over =
      "making the rink mask again for a kept frame over the launch's limits: the frame the rink mask of game keeps "
      "does not load under the limits the launch's settings give a kept frame (";
  const std::string under_the_same =
      "; stitching.rink_mask_input): the application's configurator makes the mask again for a frame it does not "
      "load, and the mask's pass keeps its frame under the same limits";
  // The test's ten-bit frame is four pixels by two of eight bytes: 64 raw bytes.
  Save(tree, ten, limit("max_raw_bytes", 64));
  told = asked();
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "a raw limit of the kept frame's own size: opened: " + Text(told.refused));
  Save(tree, ten, limit("max_raw_bytes", 63));
  told = asked();
  Expect(
      told.refused == over + "Rink-mask input dimensions exceed the supported limits" + under_the_same &&
          !told.seen.Calibrates(),
      "a raw limit one byte under the kept frame's size: refused by name, nothing seen: " + Text(told.refused));
  const uint64_t file = fs::file_size(tree.state / "rink-mask-input" / ten / "input.tiff");
  Save(tree, ten, limit("max_file_bytes", file));
  told = asked();
  Expect(!told.refused, "a file limit of the kept payload's own length: opened: " + Text(told.refused));
  Save(tree, ten, limit("max_file_bytes", file - 1));
  told = asked();
  Expect(
      told.refused == over + "Rink-mask input payload identity exceeds its limits" + under_the_same &&
          !told.seen.Calibrates(),
      "a file limit one byte under the kept payload's length: refused by name: " + Text(told.refused));
  // A launch of another precision than the frame's is refused for the limit, not seen to make its mask.
  Save(tree, ten, [&](YAML::Node& settings) {
    Box(false)(settings);
    limit("max_raw_bytes", 63)(settings);
  });
  told = asked();
  Expect(
      Says(told.refused, "over the launch's limits") && !told.seen.Calibrates(),
      "eight bits over a ten-bit frame that is over the raw limit: refused for the limit: " + Text(told.refused));
  // Not asked: the panorama's line without its mask, a scan's line, a launch already seen to make its mask.
  Save(tree, ten, limit("max_raw_bytes", 63));
  Expect(
      !asked(Panorama()).refused && !asked(scan).refused && !asked(Program(), {}, masks).refused,
      "a line that is not asked the kept frame is not asked its limits");
  // The line whose word moves the mode is the window's rule's, which reads the frame under the same limits.
  const std::vector<std::string> on{std::string(kPrecision) + "=1"};
  Expect(amd::LaunchMovesTheStitchPrecision(Resolved(on)), "the line's 1 over a game saved `auto` moves the mode");
  told = asked(Program(), on);
  Expect(!told.refused && !told.seen.Calibrates(), "and is not asked here: " + Text(told.refused));
  Expect(
      amd::StitchPrecisionIsNotTheKeptFrames(Resolved(on), Program()) ==
          std::string(kAgain) +
              "the launch's options or overlay name pipeline.hmstitcher.properties.high-bit-depth=1, and the frame "
              "the rink mask of game keeps does not read (Rink-mask input dimensions exceed the supported limits)",
      "the window's rule refuses ten bits by the line's word over a ten-bit frame over the raw limit: " +
          Text(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(on), Program())));
  Save(tree, ten, limit("max_raw_bytes", 64));
  Expect(
      !amd::StitchPrecisionIsNotTheKeptFrames(Resolved(on), Program()),
      "and opens it at a raw limit of the frame's own size");
  // Limits that do not read are the launcher's own refusal, asked of every line that makes a mask of a
  // selected time before its game is claimed (CalibrationLaunch.h): nothing is said of them here.
  Save(tree, ten, limit("max_raw_bytes", 0));
  told = asked();
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "limits that do not read are not this question's: " + Text(told.refused));

  // A KEPT FRAME THAT DOES NOT READ has no precision to see: nothing is said and nothing seen, as before
  // this question was asked (the configurator's load finds it once the game is claimed).
  const fs::path manifest = tree.state / "rink-mask-input" / ten / "manifest.yaml";
  std::string text;
  {
    std::ifstream stream(manifest, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(stream), {});
  }
  fs::permissions(manifest, fs::perms::owner_read | fs::perms::owner_write);
  std::ofstream(manifest, std::ios::binary | std::ios::trunc) << text << " ";
  Save(tree, ten, Box(false));
  Expect(!amd::KeptFrameFormat(tree.game, ten, {1 << 20, 1 << 20}).ok(), "the test's changed manifest does not read");
  told = asked();
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "a kept frame whose manifest is not its name's: nothing seen: " + Text(told.refused) + " " + told.seen.why);
  // Nor is a chapter asked for its depth where no kept frame reads: a header that gives none is not said.
  Chapter(tree.game / "right.mp4", false, "mpeg4");
  Save(tree, ten);
  told = asked();
  Expect(
      !told.refused && !told.seen.Calibrates(),
      "`auto` over a chapter without a depth and a frame that does not read: " + Text(told.refused));
  std::ofstream(manifest, std::ios::binary | std::ios::trunc) << text;
  Expect(amd::KeptFrameFormat(tree.game, ten, {1 << 20, 1 << 20}).ok(), "the manifest reads again");

  // `auto` WITH A HEADER THAT GIVES NO DEPTH: refused by name where a kept frame stands to be compared,
  // opened where none does.
  told = asked();
  Expect(
      told.refused ==
              std::string(kAgain) +
                  "pipeline.hmstitcher.properties.high-bit-depth=auto takes the cameras' own precision, and the "
                  "header of right.mp4 does not give it: the application asks a decoder once the game is claimed, "
                  "and the rink mask of game keeps the frame it was made from at ten bits (half4-bits)" &&
          !told.seen.Calibrates(),
      "`auto` over a chapter without a depth, a kept frame to compare: " + Text(told.refused));
  // A forced mode asks no chapter.
  Save(tree, ten, Box(true));
  told = asked();
  Expect(!told.refused && !told.seen.Calibrates(), "the box on over that chapter and a ten-bit frame: opened");
  Save(tree, ten);
  told = asked(Panorama());
  Expect(!told.refused, "the same on the panorama's line, where nothing is compared: " + Text(told.refused));
  Save(tree, "");
  told = asked();
  Expect(!told.refused, "the same on a game that names no kept frame: " + Text(told.refused));
  Cameras(tree, true, true);
}

void TheArchive(const Tree& tree) {
  const auto asked = [](const amd::CalibratingLine& line, const std::vector<std::string>& options = {}) {
    amd::SeenCalibration seen;
    return amd::PrecisionNotPlayed(Resolved(options), line, &seen);
  };
  const amd::CalibratingLine archive = Program({"ENCODE_FILE", "ENCODE_STITCHED_FILE"});
  amd::CalibratingLine alone = Panorama();
  alone.sinks = {"ENCODE_STITCHED_FILE"};
  // Ten bits: the stitched archive is the stitcher's ten-bit panorama.
  Cameras(tree, true, true);
  Save(tree, "");
  Expect(!asked(archive), "the stitched archive at ten bits is opened: " + Text(asked(archive)));
  // Eight bits by the game's box, by the cameras, by the line's word: refused in the sinks' side's words.
  Save(tree, "", Box(false));
  Expect(
      Says(asked(archive), kArchiveWords) && Says(asked(archive), "=false stitches at eight bits"),
      "the box off with the stitched archive: " + Text(asked(archive)));
  Expect(Says(asked(alone), kArchiveWords), "and on the panorama's line: " + Text(asked(alone)));
  Save(tree, "", [](YAML::Node& settings) { settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = false; });
  Expect(
      asked(archive) ==
          std::string(kArchiveWords) +
              "hstream_ui.camera_controls.Use_10_Bit_Grading=false stitches at "
              "eight bits)",
      "the controls' key off with the stitched archive, by its own name: " + Text(asked(archive)));
  // ONE SENTENCE for the line's own word and the game's own: what the window's rule says of a line that
  // names eight bits itself is what is said here.
  Save(tree, "");
  const std::vector<std::string> off{std::string(kPrecision) + "=0"};
  Expect(
      asked(archive, off) ==
          std::string(kArchiveWords) +
              "pipeline.hmstitcher.properties.high-bit-depth=0 stitches "
              "at eight bits)",
      "the line's 0 with the stitched archive: " + Text(asked(archive, off)));
  Expect(
      asked(archive, off) == amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), archive),
      "and the window's rule says the same sentence: " +
          Text(amd::StitchPrecisionIsNotTheKeptFrames(Resolved(off), archive)));
  Cameras(tree, false, false);
  Expect(
      asked(archive) ==
          std::string(kArchiveWords) +
              "pipeline.hmstitcher.properties.high-bit-depth=auto stitches at "
              "the cameras' eight bits)",
      "eight-bit cameras under `auto` with the stitched archive: " + Text(asked(archive)));
  // Cameras whose depth is not known here: opened as before; the sinks' side answers once the game is claimed.
  Chapter(tree.game / "right.mp4", false, "mpeg4");
  Expect(!asked(archive), "`auto` over a chapter without a depth with the stitched archive: " + Text(asked(archive)));
  Cameras(tree, false, false);
  // Program's archives are the Program picture at either precision: opened.
  Expect(!asked(Program({"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"})), "Program's archives at eight bits are opened");
  // A benchmark's line is not asked of its sinks.
  amd::CalibratingLine benchmark = Panorama();
  benchmark.benchmark = true;
  benchmark.sinks = {"ENCODE_STITCHED_FILE"};
  Expect(!asked(benchmark), "a benchmark's line is not asked of the stitched archive");
  // A SAVED MODE THAT NAMES NO MODE ends every launch in the configurator, once the game is claimed: refused
  // by name on every line, a benchmark's too, in the configurator's sentence.
  const std::string unread = "a stitch precision that does not read: ";
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = "maybe";
  });
  for (const amd::CalibratingLine& line : {Program(), archive, Panorama(), alone, benchmark})
    Expect(
        asked(line) == unread + kPrecision + " must be auto, true, false, 1, or 0",
        "a saved mode that names no mode: " + Text(asked(line)));
  Save(tree, "", [](YAML::Node& settings) {
    settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = "perhaps";
  });
  Expect(
      asked(Program()) == unread + amd::kStitchPrecisionOfTheControls + " must be auto, true, false, 1, or 0",
      "a saved mode of the controls' key that names no mode, by its own name: " + Text(asked(Program())));
  Save(tree, "", [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = YAML::Load("{a: 1}");
  });
  Expect(
      asked(Program()) == unread + kPrecision + " must be auto or a boolean",
      "a saved mode that is no scalar: " + Text(asked(Program())));
  // The line's own word that names no mode: the same sentence, which the window's rule says of it too.
  Save(tree, "");
  const std::vector<std::string> maybe{std::string(kPrecision) + "=maybe"};
  Expect(
      asked(Program(), maybe) == unread + kPrecision + " must be auto, true, false, 1, or 0" &&
          asked(Program(), maybe) == amd::StitchPrecisionIsNotTheKeptFrames(Resolved(maybe), Program()),
      "the line's own word that names no mode, in the window's rule's sentence: " + Text(asked(Program(), maybe)));
  Cameras(tree, true, true);
}

// The node at a dotted path of `settings`, made where it is not there.
YAML::Node At(const YAML::Node& settings, const std::string& path) {
  YAML::Node node = settings;
  size_t at = 0;
  for (size_t dot = path.find('.'); dot != std::string::npos; dot = path.find('.', at)) {
    node.reset(node[path.substr(at, dot - at)]);
    at = dot + 1;
  }
  return node[path.substr(at)];
}

void Set(const YAML::Node& settings, const std::string& path, const std::string& value) {
  At(settings, path) = value;
}

void TheSwitch(const Tree& tree) {
  // ONE SWITCH. Under the configurator's key, what this reads of a value is what the configurator writes over
  // the key, 1 for ten bits and 0 for eight, which is what the sources' side reads of the stitcher's switch.
  Cameras(tree, true, true);
  const std::pair<const char*, bool> values[] = {
      {"1", true}, {"0", false}, {"true", true}, {"false", false}, {"TRUE", true}, {"False", false}};
  for (const auto& [value, ten] : values) {
    Save(tree, "", [&](YAML::Node& settings) { Set(settings, kPrecision, value); });
    const auto precision = amd::PrecisionOfTheLaunch(Resolved({}));
    Expect(
        precision.ok() && precision->ten_bits && *precision->ten_bits == ten && precision->chapters == 0,
        std::string("the game's switch at ") + value + " is " + (ten ? "ten" : "eight") + " bits");
  }
  // A value with a blank is no mode to the configurator, which ends the launch for it, and the start-up
  // refuses it by name before that (TheArchive's rows): no side is asked.
  for (const char* blank : {" 1", "0 ", " true", "tr ue", " "}) {
    Save(tree, "", [&](YAML::Node& settings) { Set(settings, kPrecision, blank); });
    Expect(
        !amd::PrecisionOfTheLaunch(Resolved({})).ok(),
        std::string("a value with a blank names no mode: [") + blank + "]");
  }
  // The switch under another name, in a layer under the launch's own: refused by name on every line, a
  // benchmark's too, whatever its value. The side would read it, or the stitcher would, and the configurator
  // decides the cameras' format, the tone and the kept frame by its own key.
  const auto asked = [](const amd::CalibratingLine& line, const std::vector<std::string>& options = {}) {
    amd::SeenCalibration seen;
    return amd::PrecisionNotPlayed(Resolved(options), line, &seen);
  };
  amd::CalibratingLine benchmark = Panorama();
  benchmark.benchmark = true;
  // The other names, by the rule the stitcher's bin and the sources' side read by: every spelling of the
  // typed property but the configurator's own (GLib takes `_` for `-` at each place, and so does the side),
  // and the stitcher's two private names.
  const char* const kOthers[] = {
      "pipeline.hmstitcher.properties.high_bit_depth",
      "pipeline.hmstitcher.properties.high-bit_depth",
      "pipeline.hmstitcher.properties.high_bit-depth",
      "pipeline.hmstitcher.private-properties.high-bit-depth",
      "pipeline.hmstitcher.private-properties.high_bit_depth",
  };
  {
    // What the reader of the names finds in a document, in the document's order, and what it leaves.
    YAML::Node document = YAML::Load(
        "pipeline: {hmstitcher: {properties: {high-bit-depth: auto, high_bit-depth: 1, blend-mode: alpha, "
        "high-bit_depth: ~, highbitdepth: 1, high.bit.depth: 1}, private-properties: {high_bit_depth: 0, "
        "high-bit_depth: 0, emit-frame-pair-meta: 1}}}");
    const std::vector<std::string> found = amd::OtherNamesOfTheStitchPrecision(document);
    Expect(
        found ==
            std::vector<std::string>{
                "pipeline.hmstitcher.properties.high_bit-depth",
                "pipeline.hmstitcher.properties.high-bit_depth",
                "pipeline.hmstitcher.private-properties.high_bit_depth"},
        "the other names of a document: the typed property's other spellings, a null among them, and the "
        "stitcher's own private names; not the configurator's key, nor a name that is no spelling of it");
    Expect(
        amd::OtherNamesOfTheStitchPrecision(YAML::Load("pipeline: {hmstitcher: {properties: [1, 2]}}")).empty() &&
            amd::OtherNamesOfTheStitchPrecision(YAML::Load("pipeline: {hmstitcher: 3}")).empty() &&
            amd::OtherNamesOfTheStitchPrecision(YAML::Load("rink: {}")).empty(),
        "a stitcher's section that is no map, or none, names nothing");
  }
  for (const char* other : kOthers) {
    const std::string words =
        std::string("a stitch precision under another name than the configurator's: the launch's settings name ") +
        other + ", which the stitcher or its bin reads as the stitcher's precision, and of the stitcher's " +
        "settings the configurator decides the precision by pipeline.hmstitcher.properties.high-bit-depth alone";
    for (const char* value : {"0", "1", " 1", "perhaps"}) {
      Save(tree, "", [&](YAML::Node& settings) { Set(settings, other, value); });
      Expect(asked(Program()) == words, std::string(other) + "=" + value + " in the game: " + Text(asked(Program())));
      Expect(asked(Panorama()) == words, std::string(other) + " on the panorama's line: " + Text(asked(Panorama())));
      Expect(asked(benchmark) == words, std::string(other) + " on a benchmark's line: " + Text(asked(benchmark)));
    }
    // A name that holds nothing is named all the same: the bin's parser makes a text of it.
    Save(tree, "", [&](YAML::Node& settings) { At(settings, other) = YAML::Node(YAML::NodeType::Null); });
    Expect(asked(Program()) == words, std::string(other) + " at nothing in the game: " + Text(asked(Program())));
    // By the account's settings, a layer under the launch's own too.
    Save(tree, "");
    YAML::Node account(YAML::NodeType::Map);
    Set(account, other, "0");
    Expect(account["pipeline"].IsMap(), "the test's account names the key");
    Write(tree.home / ".hstream" / "hstream.yaml", account);
    Expect(asked(Program()) == words, std::string(other) + " in the account's settings: " + Text(asked(Program())));
    Write(tree.home / ".hstream" / "hstream.yaml", YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}"));
    // By the launch's own options the name is its table's to refuse (ProgramLaunch.h, CalibrationLaunch.h):
    // nothing is said of it here.
    Expect(
        !asked(Program(), {std::string(other) + "=0"}),
        std::string(other) +
            " by the line's own option is not this question's: " + Text(asked(Program(), {std::string(other) + "=0"})));
  }
  // The configurator's key itself is no other name.
  Save(tree, "", Box(false));
  Expect(!asked(Program()), "the configurator's own key is asked nothing here: " + Text(asked(Program())));
  Save(tree, "");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "usage: StitchPrecisionTest BASELINE STRUCTURAL CAMERA INFERENCE\n";
    return 2;
  }
  Tree tree = MakeTree("stitch-precision", argv + 1);
  TheMode(tree);
  TheKeptFrame(tree);
  TheArchive(tree);
  TheSwitch(tree);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
