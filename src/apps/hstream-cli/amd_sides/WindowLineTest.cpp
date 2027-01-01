// What the AMD start-up reads of the main window's line that plays (WindowLine.h), on a game of the test's
// own: the synchronization method against the method the launch resolves without its own word, the stitcher's
// precision by its two rules, each refusal by its words, and the configurator's statements the readings write
// a second time. The kept frame of a rink mask is made with the stitching library's own writer and the
// chapters with ffmpeg; nothing is launched and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 30h.
#include <algorithm>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

namespace {
using namespace launch_test;

const char kMethod[] = "stitching.sync_method";
const char kPrecision[] = "pipeline.hmstitcher.properties.high-bit-depth";

// A line of Program with a preview, of the panorama alone, and of Program with the stitched archive.
amd::CalibratingLine Program(std::set<std::string> sinks = {"RENDER"}) {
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

// The game's settings with a change, written.
void Save(const Tree& tree, const std::function<void(YAML::Node&)>& change = {}) {
  YAML::Node settings = YAML::Clone(tree.saved);
  if (change)
    change(settings);
  Write(tree.settings, settings);
}

// A chapter of a camera with a video track of eight or of ten bits, made with ffmpeg: H.264, whose header states
// its depth, or another codec, whose header states none.
void Chapter(const fs::path& file, bool ten_bits, const char* codec = "libx264") {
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

// The game's settings naming a kept frame for its mask of a selected time.
void SaveWithKeptFrame(const Tree& tree, const std::string& id, const std::function<void(YAML::Node&)>& more = {}) {
  Save(tree, [&](YAML::Node& settings) {
    settings["rink"]["mask_frame"] = YAML::Load(
        "{selection: '-00:00:01', recording_time_ns: 1000, sources: [{video: left.mp4, seconds: 0.1}, "
        "{video: right.mp4, seconds: 0.1}]}");
    settings["rink"]["mask_frame"]["input_id"] = id;
    if (more)
      more(settings);
  });
}

void TheTables() {
  // The two keys are lines of the playback's table, and of no other table of the calibration's own: a launch
  // the start-up sees calibrate names them by the window's table of such a line (unit 30i,
  // WindowCalibration.h), and a line that is none of the window's names neither.
  for (const char* key : {kMethod, kPrecision}) {
    Expect(amd::PlaybackMayName(key), std::string("a playback line may name ") + key);
    Expect(amd::CalibratingLineMayName(key), std::string("a line that may calibrate and plays may name ") + key);
    Expect(!amd::CalibrationMayName(key), std::string("a launch that calibrates may not name ") + key);
  }
  Expect(
      std::string(amd::kSynchronizationMethod) == kMethod && std::string(amd::kStitchPrecision) == kPrecision,
      "the two keys are the ones the window writes");
  const auto launch = Resolved({std::string(kMethod) + "=audio", std::string(kPrecision) + "=auto"});
  Expect(
      !amd::CalibratingLineNamesMore(launch),
      "a line that plays is not refused for naming the two: " + Text(amd::CalibratingLineNamesMore(launch)));
  for (const amd::CalibratingLine& line : {Program(), Panorama()})
    Expect(
        !amd::CalibrationNamesOutsideItsTable(launch, line),
        "a line of the window's that calibrates names the two: " +
            Text(amd::CalibrationNamesOutsideItsTable(launch, line)));
  amd::CalibratingLine retains = Panorama();
  retains.materializes = true;
  Expect(
      Says(amd::CalibrationNamesOutsideItsTable(launch, retains), "calibrating: the launch's options or overlay name "),
      "a line that only retains a plan's frames is refused for naming one: " +
          Text(amd::CalibrationNamesOutsideItsTable(launch, retains)));
  // Their other spellings stay what they were: no line of a table.
  for (const char* other :
       {"stitching.sync-method",
        "pipeline.hmstitcher.high-bit-depth",
        "pipeline.hmstitcher.properties.high_bit_depth",
        "pipeline.hmstitcher.private-properties.high-bit-depth",
        "hstream_ui.camera_controls.Use_10_Bit_Grading"})
    Expect(!amd::PlaybackMayName(other), std::string("another spelling is not opened: ") + other);
}

void TheMethod(const Tree& tree) {
  const auto asked = [](const std::vector<std::string>& options, const fs::path& overlay = {}) {
    return amd::SynchronizationIsNotTheSavedGames(Resolved(options, overlay));
  };
  const auto option = [](const std::string& value) {
    return std::vector<std::string>{std::string(kMethod) + "=" + value};
  };
  Save(tree);
  Expect(!asked({}), "a line that names no method is not asked: " + Text(asked({})));
  // The baseline's method is `audio`, and the game and the account name none.
  Expect(!asked(option("audio")), "the baseline's method by the line: " + Text(asked(option("audio"))));
  const auto another = asked(option("imu"));
  Expect(
      Says(
          another, "synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=imu") &&
          Says(another, "the settings of game under the launch's own give audio") &&
          Says(another, "drop the game's saved camera roles and offsets"),
      "another method than the launch resolves without the line: " + Text(another));
  Expect(
      Says(asked(option("auto")), "synchronizing the cameras again: "),
      "`auto` over `audio`: " + Text(asked(option("auto"))));
  // The question is asked of what the launch names itself. A saved method that is none is the configurator's to
  // refuse of a line that does not name the key; another setting by the line, and a key that only begins as the
  // method's, name no method.
  Save(tree, [](YAML::Node& settings) { settings["stitching"]["sync_method"] = "sideways"; });
  Expect(!asked({}), "a line that names no method is not asked of a saved method that is none: " + Text(asked({})));
  const std::vector<std::string> elsewhere{"playback.realtime=false"};
  Expect(!asked(elsewhere), "nor is a line that names another setting: " + Text(asked(elsewhere)));
  const std::vector<std::string> begins{std::string(kMethod) + "_of_another=imu"};
  Expect(!asked(begins), "nor is a line that names a key that only begins as the method's: " + Text(asked(begins)));
  Expect(
      Says(asked(option("audio")), "under the launch's own give sideways"),
      "a method by the line over a saved one that is none: " + Text(asked(option("audio"))));
  Save(tree, [](YAML::Node& settings) { settings["stitching"]["sync_method"] = YAML::Load("[audio]"); });
  Expect(
      Says(asked(option("audio")), "under the launch's own give a list"),
      "a method by the line over a saved one that is no one text: " + Text(asked(option("audio"))));
  // The game's own method is the one a line is held to.
  Save(tree, [](YAML::Node& settings) { settings["stitching"]["sync_method"] = "imu"; });
  Expect(!asked(option("imu")), "the game's own method by the line: " + Text(asked(option("imu"))));
  Expect(
      Says(asked(option("audio")), "under the launch's own give imu"),
      "the baseline's method over a game that saves another: " + Text(asked(option("audio"))));
  // The account's, where the game names none.
  Save(tree);
  Write(tree.home / ".hstream" / "hstream.yaml", YAML::Load("stitching: {sync_method: auto}"));
  Expect(!asked(option("auto")), "the account's method by the line: " + Text(asked(option("auto"))));
  Expect(
      Says(asked(option("audio")), "under the launch's own give auto"),
      "the baseline's method over an account that saves another: " + Text(asked(option("audio"))));
  Write(tree.home / ".hstream" / "hstream.yaml", YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}"));
  // The record of a game's synchronization plays no part: the configurator compares it for every line, the
  // line without the key too.
  Save(tree, [](YAML::Node& settings) {
    settings["game"]["stitching"]["source_identity"] = YAML::Load("{version: 1, sync_method: imu, rink_model: m}");
  });
  Expect(!asked(option("audio")), "a record of another method changes nothing here: " + Text(asked(option("audio"))));
  Expect(
      Says(asked(option("imu")), "synchronizing the cameras again: "),
      "the record's method is not the launch's: " + Text(asked(option("imu"))));
  Save(tree);
  // By the overlay, which is of the launch's own rank too.
  const fs::path overlay = tree.root / "overlay.yaml";
  Write(overlay, YAML::Load("stitching: {sync_method: imu}"));
  Expect(
      Says(asked({}, overlay), "stitching.sync_method=imu"),
      "another method by the overlay: " + Text(asked({}, overlay)));
  Write(overlay, YAML::Load("stitching: {sync_method: audio}"));
  Expect(!asked({}, overlay), "the saved method by the overlay: " + Text(asked({}, overlay)));
  // A value the library does not take, in its words; and one that is no one text.
  const auto word = asked(option("sideways"));
  Expect(
      Says(word, "a synchronization method that does not read (stitching.sync_method): ") && Says(word, "sideways"),
      "a method that is none: " + Text(word));
  Expect(
      Says(asked(option("Audio")), "a synchronization method that does not read"),
      "the library takes its three words as they are written: " + Text(asked(option("Audio"))));
  const auto map = asked({std::string(kMethod) + ".x=1"});
  Expect(
      Says(map, "the launch's options or overlay make it a map, where the application reads one text"),
      "a key below the method's: " + Text(map));
  Write(overlay, YAML::Load("stitching: {sync_method: [audio]}"));
  Expect(Says(asked({}, overlay), "make it a list"), "a list by the overlay: " + Text(asked({}, overlay)));
}

void TheModes() {
  using Mode = amd::StitchPrecisionMode;
  const auto read = [](const char* text) { return amd::ReadStitchPrecisionMode(YAML::Load(text)); };
  Expect(
      read("auto") == Mode::kAuto && read("AUTO") == Mode::kAuto && read("Auto") == Mode::kAuto, "auto, of any case");
  Expect(read("true") == Mode::kOn && read("1") == Mode::kOn && read("TRUE") == Mode::kOn, "on: true and 1");
  Expect(read("false") == Mode::kOff && read("0") == Mode::kOff && read("False") == Mode::kOff, "off: false and 0");
  for (const char* none : {"2", "yes", "on", "''", "[1]", "{a: 1}", "~", "10"})
    Expect(!read(none), std::string("no mode: ") + none);
  Expect(!amd::ReadStitchPrecisionMode(YAML::Node()), "no mode: nothing");
  // The configurator's choice between the two keys: the higher rank, and the stitcher's own where they are equal.
  const auto resolve = [](const char* document, const hm::config::LeafRanks& ranks) {
    return amd::ResolveStitchPrecisionMode(YAML::Load(document), ranks);
  };
  const char both[] =
      "pipeline: {hmstitcher: {properties: {high-bit-depth: auto}}}\n"
      "hstream_ui: {camera_controls: {Use_10_Bit_Grading: true}}\n";
  Expect(resolve(both, {}) == Mode::kAuto, "two keys of no rank: the stitcher's own");
  Expect(resolve(both, {{amd::kStitchPrecisionOfTheControls, 2}}) == Mode::kOn, "the controls' key of the higher rank");
  Expect(
      resolve(both, {{amd::kStitchPrecisionOfTheControls, 2}, {amd::kStitchPrecision, 2}}) == Mode::kAuto,
      "two keys of one rank: the stitcher's own");
  Expect(
      resolve(both, {{amd::kStitchPrecisionOfTheControls, 1}, {amd::kStitchPrecision, 2}}) == Mode::kAuto,
      "the stitcher's key of the higher rank");
  Expect(
      resolve(both, {{amd::kStitchPrecisionOfTheControls, 2}, {amd::kStitchPrecision, 1}}) == Mode::kOn,
      "the controls' key over the stitcher's of a lower rank");
  Expect(
      resolve("hstream_ui: {camera_controls: {Use_10_Bit_Grading: false}}", {}) == Mode::kOff,
      "the controls' key alone");
  Expect(
      resolve(
          "pipeline: {hmstitcher: {properties: {high-bit-depth: ~}}}\n"
          "hstream_ui: {camera_controls: {Use_10_Bit_Grading: 1}}",
          {{amd::kStitchPrecision, 2}}) == Mode::kOn,
      "a key that holds nothing is no candidate");
  Expect(resolve("{}", {}) == Mode::kAuto, "neither key: auto");
  Expect(
      !resolve("pipeline: {hmstitcher: {properties: {high-bit-depth: sometimes}}}", {}),
      "a chosen value that names no mode");
  Expect(
      !resolve("pipeline: {hmstitcher: {properties: {high-bit-depth: {x: 1}}}}", {}), "a chosen value that is a map");
}

void ThePrecision(Tree& tree) {
  const auto asked = [](const std::vector<std::string>& options,
                        const amd::CalibratingLine& line = Program(),
                        const fs::path& overlay = {}) {
    return amd::StitchPrecisionIsNotTheKeptFrames(Resolved(options, overlay), line);
  };
  const auto option = [](const std::string& value) {
    return std::vector<std::string>{std::string(kPrecision) + "=" + value};
  };
  const std::string none(64, 'b');
  // The cameras' two recordings, which a kept frame names: files that are no video yet.
  std::ofstream(tree.game / "left.mp4") << "no video";
  std::ofstream(tree.game / "right.mp4") << "no video";
  const std::string ten = KeptFrame(tree, "half4-bits"), eight = KeptFrame(tree, "rgba8");

  // RULE (i): the line's mode is the one the launch resolves without its own word. Nothing is read: the game
  // names a kept frame that is not there, and cameras that are no video.
  SaveWithKeptFrame(tree, none);
  Expect(!asked({}), "a line that names no precision is not asked: " + Text(asked({})));
  Expect(!asked(option("auto")), "the baseline's `auto` by the line, and nothing read: " + Text(asked(option("auto"))));
  Expect(!asked(option("AUTO")), "of any case: " + Text(asked(option("AUTO"))));
  // Whether the line's word moves the mode, as the start-up's own question of every line asks it
  // (StitchPrecision.h): a word that names no mode is asked as one that does, and is refused below.
  Expect(!amd::LaunchMovesTheStitchPrecision(Resolved({})), "a line that names no precision moves no mode");
  Expect(!amd::LaunchMovesTheStitchPrecision(Resolved(option("auto"))), "the baseline's `auto` by the line moves none");
  Expect(amd::LaunchMovesTheStitchPrecision(Resolved(option("1"))), "the line's 1 over `auto` moves the mode");
  Expect(amd::LaunchMovesTheStitchPrecision(Resolved(option("0"))), "the line's 0 over `auto` moves the mode");
  Expect(
      amd::LaunchMovesTheStitchPrecision(Resolved(option("2"))), "a word that names no mode is asked as one that does");
  // The window's Save Preset writes a forced mode as a boolean, and its line says 1 or 0.
  SaveWithKeptFrame(tree, none, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = true;
  });
  Expect(!asked(option("1")), "a saved `true` and the line's 1 are one mode: " + Text(asked(option("1"))));
  Expect(!asked(option("true")), "a saved `true` and the line's true: " + Text(asked(option("true"))));
  SaveWithKeptFrame(tree, none, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = false;
  });
  Expect(!asked(option("0")), "a saved `false` and the line's 0 are one mode: " + Text(asked(option("0"))));
  // The controls' older key in the game outranks the baseline's `auto`: the launch without the line's word is forced.
  SaveWithKeptFrame(
      tree, none, [](YAML::Node& settings) { settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = true; });
  Expect(!asked(option("1")), "the controls' saved key and the line's 1 are one mode: " + Text(asked(option("1"))));
  Expect(
      Says(asked(option("auto")), "making the rink mask again at another precision: "),
      "`auto` over a game the controls' key forces is another mode, and the frame is read: " +
          Text(asked(option("auto"))));
  // The account's settings are a layer under the launch's too, of a rank above the baseline's.
  SaveWithKeptFrame(tree, none);
  Write(
      tree.home / ".hstream" / "hstream.yaml", YAML::Load("hstream_ui: {camera_controls: {Use_10_Bit_Grading: true}}"));
  Expect(!asked(option("1")), "the account's controls' key and the line's 1 are one mode: " + Text(asked(option("1"))));
  // The game's layer against the account's: the game saves the controls' key and the account the stitcher's
  // own. A key of the game's rank is taken over a key of the account's, whichever of the two keys each is, so
  // the launch without the line's word is forced on, and the line at that mode is open with nothing read (the
  // frame this game names is not there).
  SaveWithKeptFrame(
      tree, none, [](YAML::Node& settings) { settings["hstream_ui"]["camera_controls"]["Use_10_Bit_Grading"] = true; });
  Write(
      tree.home / ".hstream" / "hstream.yaml",
      YAML::Load("pipeline: {hmstitcher: {properties: {high-bit-depth: false}}}"));
  Expect(
      !asked(option("1")),
      "the game's controls' key over the account's stitcher's key: the line at the game's mode, and nothing read: " +
          Text(asked(option("1"))));
  Expect(
      Says(asked(option("0")), "making the rink mask again at another precision: ") &&
          Says(asked(option("0")), "the frame the rink mask of game keeps does not read ("),
      "and the line at the account's mode is another mode than the launch's, so the frame is read: " +
          Text(asked(option("0"))));
  Write(tree.home / ".hstream" / "hstream.yaml", YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}"));

  // RULE (ii): another mode. The precision the word gives is held to the frame the mask keeps, EIGHT BITS as
  // ten (unit 30k: an eight-bit stitch plays, and the word at eight bits is opened as the word at ten is).
  const std::string lower =
      "making the rink mask again at another precision: the launch's options or overlay name "
      "pipeline.hmstitcher.properties.high-bit-depth=0, which stitches at eight bits, and the rink mask of game "
      "keeps the frame it was made from at ten bits (half4-bits): the application's configurator makes the mask "
      "again for another precision, which a line that plays does not";
  SaveWithKeptFrame(tree, ten);
  Expect(asked(option("0")) == lower, "eight bits forced over a frame kept at ten: " + Text(asked(option("0"))));
  SaveWithKeptFrame(tree, eight);
  Expect(!asked(option("0")), "eight bits forced over a frame kept at eight: " + Text(asked(option("0"))));
  Expect(
      !asked(option("false"), Panorama()),
      "eight bits forced on the panorama alone, which makes no mask: " + Text(asked(option("false"), Panorama())));
  // TEN BITS by another mode's word, against the frame the mask keeps.
  SaveWithKeptFrame(tree, ten);
  Expect(!asked(option("1")), "ten bits forced over a frame kept at ten: " + Text(asked(option("1"))));
  SaveWithKeptFrame(tree, eight);
  const auto higher = asked(option("true"));
  Expect(
      Says(higher, "making the rink mask again at another precision: ") &&
          Says(higher, "=true, which stitches at ten bits") && Says(higher, "at eight bits (rgba8)"),
      "ten bits forced over a frame kept at eight: " + Text(higher));
  // What compares nothing: the panorama's line without its mask, a mask of the first frame, a game that names
  // no kept frame. Either precision is opened there.
  Expect(
      !asked(option("true"), Panorama()),
      "the panorama alone makes no mask: " + Text(asked(option("true"), Panorama())));
  Expect(
      Says(asked(option("true"), Panorama(true)), "making the rink mask again"),
      "the panorama with its mask is asked: " + Text(asked(option("true"), Panorama(true))));
  SaveWithKeptFrame(tree, eight, [](YAML::Node& settings) {
    settings["stitching"]["rink_mask_frame_time"] = "auto";
    settings["rink"]["mask_frame"]["selection"] = "auto";
  });
  Expect(!asked(option("true")), "a mask of the first frame keeps no frame to compare: " + Text(asked(option("true"))));
  Expect(!asked(option("0")), "eight bits over a mask of the first frame: " + Text(asked(option("0"))));
  Save(tree);
  Expect(!asked(option("1")), "ten bits on a game that names no kept frame: " + Text(asked(option("1"))));
  Expect(!asked(option("0")), "eight bits on a game that names no kept frame: " + Text(asked(option("0"))));
  Save(tree, [](YAML::Node& settings) { settings["rink"]["mask_frame"]["input_id"] = YAML::Load("[a]"); });
  Expect(!asked(option("1")), "a kept frame's name that is no text names none: " + Text(asked(option("1"))));
  // A value under the launch's own that is no mode is no mode to be equal to: the line is asked as of
  // another mode, and its precision held to the kept frame.
  SaveWithKeptFrame(
      tree, ten, [](YAML::Node& settings) { settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = 2; });
  Expect(
      asked(option("0")) == lower,
      "eight bits over a saved value that is no mode and a frame kept at ten: " + Text(asked(option("0"))));
  Expect(!asked(option("1")), "ten bits over that value and a frame kept at ten: " + Text(asked(option("1"))));
  SaveWithKeptFrame(
      tree, none, [](YAML::Node& settings) { settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = 2; });
  Expect(
      Says(asked(option("1")), "the frame the rink mask of game keeps does not read ("),
      "ten bits over that value, and the kept frame is read: " + Text(asked(option("1"))));
  // A kept frame that does not read.
  SaveWithKeptFrame(tree, none);
  const auto gone = asked(option("1"));
  Expect(
      Says(gone, "making the rink mask again at another precision: ") &&
          Says(gone, "the frame the rink mask of game keeps does not read (") && Says(gone, "missing"),
      "a kept frame that is not there: " + Text(gone));

  // `auto` over a forced launch takes the cameras' own precision, from every saved chapter's header.
  const auto forced = [&](const std::string& id, bool on, const std::vector<std::string>& left) {
    SaveWithKeptFrame(tree, id, [&](YAML::Node& settings) {
      settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = on;
      settings["game"]["videos"]["left"] = left;
    });
  };
  forced(ten, true, {"left.mp4"});
  const auto headless = asked(option("auto"));
  Expect(
      Says(headless, "which takes the cameras' own precision, and the header of left.mp4 does not give it"),
      "a camera whose header gives no depth: " + Text(headless));
  Chapter(tree.game / "left10.mp4", true);
  Chapter(tree.game / "left10b.mp4", true);
  Chapter(tree.game / "left8.mp4", false);
  Chapter(tree.game / "right.mp4", true);
  forced(ten, true, {"left10.mp4", "left10b.mp4"});
  Expect(!asked(option("auto")), "`auto` on ten-bit cameras over a frame kept at ten: " + Text(asked(option("auto"))));
  forced(eight, false, {"left10.mp4", "left10b.mp4"});
  Expect(
      Says(asked(option("auto")), "=auto, which stitches at ten bits") &&
          Says(asked(option("auto")), "at eight bits (rgba8)"),
      "`auto` on ten-bit cameras over a frame kept at eight: " + Text(asked(option("auto"))));
  forced(ten, true, {"left10.mp4", "left8.mp4"});
  Expect(
      Says(asked(option("auto")), "=auto, which stitches at eight bits") &&
          Says(asked(option("auto")), "at ten bits (half4-bits)"),
      "one eight-bit chapter makes the cameras eight bits, over a frame kept at ten: " + Text(asked(option("auto"))));
  forced(eight, true, {"left10.mp4", "left8.mp4"});
  Expect(
      !asked(option("auto")), "`auto` on eight-bit cameras over a frame kept at eight: " + Text(asked(option("auto"))));
  // Both cameras' chapters are read; a header that reads and states no depth is the decoder's to answer, once
  // the game is claimed; and a game that saves no cameras has none to read.
  SaveWithKeptFrame(tree, ten, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = true;
    settings["game"]["videos"]["left"] = std::vector<std::string>{"left10.mp4"};
    settings["game"]["videos"]["right"] = std::vector<std::string>{"left8.mp4"};
  });
  Expect(
      Says(asked(option("auto")), "=auto, which stitches at eight bits") &&
          Says(asked(option("auto")), "at ten bits (half4-bits)"),
      "an eight-bit chapter of the right camera: " + Text(asked(option("auto"))));
  Chapter(tree.game / "other.mp4", false, "mpeg4");
  forced(ten, true, {"left10.mp4", "other.mp4"});
  Expect(
      Says(asked(option("auto")), "the header of other.mp4 does not give it"),
      "a chapter whose header reads and states no depth: " + Text(asked(option("auto"))));
  SaveWithKeptFrame(tree, ten, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = true;
    settings["game"].remove("videos");
  });
  Expect(
      Says(asked(option("auto")), "making the rink mask again at another precision: ") &&
          Says(
              asked(option("auto")),
              "which takes the cameras' own precision, and game saves no cameras to read it from"),
      "`auto` on a game that saves no cameras: " + Text(asked(option("auto"))));
  // Where nothing is compared `auto` is still asked what the cameras are, in the stitch's own words: the
  // panorama alone, on cameras whose header gives no depth, then on ten-bit ones and on eight-bit ones.
  forced(ten, true, {"left10.mp4", "other.mp4"});
  Expect(
      Says(asked(option("auto"), Panorama()), "stitching at a precision the launch's own word gives: ") &&
          Says(asked(option("auto"), Panorama()), "the header of other.mp4 does not give it"),
      "`auto` on the panorama alone, a header without a depth: " + Text(asked(option("auto"), Panorama())));
  forced(ten, true, {"left10.mp4", "left10b.mp4"});
  Expect(
      !asked(option("auto"), Panorama()),
      "`auto` on the panorama alone over ten-bit cameras: " + Text(asked(option("auto"), Panorama())));
  forced(ten, true, {"left10.mp4", "left8.mp4"});
  Expect(
      !asked(option("auto"), Panorama()),
      "`auto` on the panorama alone over eight-bit cameras: " + Text(asked(option("auto"), Panorama())));

  // The stitched archive takes the stitcher's ten-bit panorama: eight bits are refused in the sinks' words.
  const amd::CalibratingLine archive = Program({"RENDER", "ENCODE_FILE", "ENCODE_STITCHED_FILE"});
  const char kArchive[] = "a stitched archive from a panorama that is not the stitcher's ten-bit one (";
  forced(eight, false, {"left10.mp4"});
  Expect(
      Says(
          asked(option("0"), archive),
          std::string(kArchive) +
              "pipeline.hmstitcher.properties.high-bit-depth=0 "
              "stitches at eight bits)"),
      "a forced eight bits with the stitched archive, though the launch is eight bits without the line too: " +
          Text(asked(option("0"), archive)));
  Expect(
      !asked(option("0"), Program({"RENDER", "ENCODE_FILE"})),
      "the same line without the stitched archive: " + Text(asked(option("0"), Program({"RENDER", "ENCODE_FILE"}))));
  forced(ten, false, {"left10.mp4"});
  Expect(
      !asked(option("1"), archive), "ten bits forced with the stitched archive: " + Text(asked(option("1"), archive)));
  forced(eight, true, {"left10.mp4", "left8.mp4"});
  Expect(
      Says(
          asked(option("auto"), archive),
          std::string(kArchive) +
              "pipeline.hmstitcher.properties.high-bit-depth=auto "
              "stitches at the cameras' eight bits)"),
      "`auto` on eight-bit cameras with the stitched archive: " + Text(asked(option("auto"), archive)));
  // Without a kept frame the archive still asks what the cameras are.
  Save(tree, [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = true;
    settings["game"]["videos"]["left"] = std::vector<std::string>{"left10.mp4", "left8.mp4"};
  });
  Expect(
      Says(
          asked(option("auto"), archive),
          std::string(kArchive) +
              "pipeline.hmstitcher.properties.high-bit-depth=auto "
              "stitches at the cameras' eight bits)"),
      "`auto` on eight-bit cameras with the stitched archive and no kept frame: " +
          Text(asked(option("auto"), archive)));
  // Under rule (i) `auto` reads nothing, the stitched archive on the line or not.
  Save(tree, [](YAML::Node& settings) { settings["game"]["videos"]["left"] = std::vector<std::string>{"left8.mp4"}; });
  Expect(
      !asked(option("auto"), archive),
      "`auto` over `auto` is not asked what its cameras are: " + Text(asked(option("auto"), archive)));

  // The question is asked of what the launch names itself: a saved value that is no mode is the configurator's
  // to refuse of a line that does not name the key, and a key that only begins as the precision's is another key.
  Save(tree, [](YAML::Node& settings) { settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = 2; });
  Expect(
      !asked({}), "a line that names no precision is not asked of a saved value that is no mode: " + Text(asked({})));
  const std::vector<std::string> elsewhere{"playback.realtime=false"};
  Expect(!asked(elsewhere), "nor is a line that names another setting: " + Text(asked(elsewhere)));
  const std::vector<std::string> begins{std::string(kPrecision) + "-of-another=1"};
  Expect(!asked(begins), "nor is a line that names a key that only begins as the precision's: " + Text(asked(begins)));

  // A value that names no mode, in the configurator's words.
  Save(tree);
  Expect(
      Says(
          asked(option("2")),
          "a stitch precision that does not read: pipeline.hmstitcher.properties.high-bit-depth "
          "must be auto, true, false, 1, or 0"),
      "a value that is no mode: " + Text(asked(option("2"))));
  Expect(
      Says(asked({std::string(kPrecision) + ".x=1"}), "high-bit-depth must be auto or a boolean"),
      "a key below the precision's: " + Text(asked({std::string(kPrecision) + ".x=1"})));
  const fs::path overlay = tree.root / "precision.yaml";
  Write(overlay, YAML::Load("pipeline: {hmstitcher: {properties: {high-bit-depth: false}}}"));
  SaveWithKeptFrame(tree, ten);
  Expect(
      Says(asked({}, Program(), overlay), "=false, which stitches at eight bits"),
      "another precision by the overlay: " + Text(asked({}, Program(), overlay)));
}

void TheLine(Tree& tree) {
  // Both questions, of a line the start-up sees play alone.
  const std::string ten = KeptFrame(tree, "half4-bits");
  SaveWithKeptFrame(tree, ten);
  amd::SeenCalibration plays, calibrates;
  calibrates.masks = true;
  const auto asked = [&](const std::vector<std::string>& options, const amd::SeenCalibration& seen) {
    return amd::WindowLineNotPlayed(Resolved(options), Program(), seen);
  };
  const std::vector<std::string> window{std::string(kMethod) + "=audio", std::string(kPrecision) + "=auto"};
  Expect(!asked(window, plays), "the window's two keys at what the game is saved with: " + Text(asked(window, plays)));
  Expect(!asked({}, plays), "a line that names neither: " + Text(asked({}, plays)));
  const std::vector<std::string> method{std::string(kMethod) + "=imu", std::string(kPrecision) + "=auto"};
  Expect(
      Says(asked(method, plays), "synchronizing the cameras again: "), "another method: " + Text(asked(method, plays)));
  const std::vector<std::string> precision{std::string(kMethod) + "=audio", std::string(kPrecision) + "=0"};
  Expect(
      Says(asked(precision, plays), "making the rink mask again at another precision: ") &&
          Says(asked(precision, plays), "at ten bits (half4-bits)"),
      "eight bits by the line's word over a frame kept at ten: " + Text(asked(precision, plays)));
  const std::vector<std::string> both{std::string(kMethod) + "=imu", std::string(kPrecision) + "=0"};
  Expect(
      Says(asked(both, plays), "synchronizing the cameras again: "),
      "both: the method is said: " + Text(asked(both, plays)));
  // A launch the start-up sees calibrate is asked by the window's table of such a line (WindowCalibration.h),
  // and is not asked here.
  for (const auto* options : {&method, &precision, &both})
    Expect(!asked(*options, calibrates), "a launch that calibrates is not asked: " + Text(asked(*options, calibrates)));
  // Nothing is written by any of it: the tree is as it was once the kept frame's file and the chapters'
  // headers were read. The game forces eight bits over ten-bit cameras and a frame kept at eight, so that the
  // window's `auto` is another mode, gives ten bits and reads both.
  SaveWithKeptFrame(tree, KeptFrame(tree, "rgba8"), [](YAML::Node& settings) {
    settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = false;
    settings["game"]["videos"]["left"] = std::vector<std::string>{"left10.mp4", "left10b.mp4"};
  });
  const std::string before = Listing(tree.root);
  Expect(
      Says(asked(window, plays), "=auto, which stitches at ten bits") &&
          Says(asked(window, plays), "at eight bits (rgba8)"),
      "the chapters and the kept frame are read: " + Text(asked(window, plays)));
  (void)asked(both, plays);
  (void)asked(precision, plays);
  Expect(Listing(tree.root) == before, "the readings write nothing into the test's tree");
}

void TheConfiguratorsStatements(const char* source) {
  const std::string code = Read(source);
  Expect(!code.empty(), std::string("the configurator's source is read: ") + source);
  for (const char* statement : amd::kStitchPrecisionStatements) {
    const size_t first = code.find(statement);
    Expect(
        first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
        std::string("the configurator's statement stands once: ") + statement);
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cout << "usage: WindowLineTest BASELINE STRUCTURAL CAMERA INFERENCE CONFIGURATOR\n";
    return 2;
  }
  Tree tree = MakeTree("window-line", argv + 1);
  TheTables();
  TheMethod(tree);
  TheModes();
  ThePrecision(tree);
  TheLine(tree);
  TheConfiguratorsStatements(argv[5]);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
