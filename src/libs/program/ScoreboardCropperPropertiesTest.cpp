// What a launch's scoreboard settings become for the shared play cropper.
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "absl/strings/escaping.h"
#include "absl/strings/str_split.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
// The cropper reads its private configuration as `key=value` entries between
// semicolons. Every entry here must be one, and no key may repeat.
std::map<std::string, std::string> Entries(const std::string& text) {
  Check(!text.empty() && text.front() == ';', "The properties do not start an entry: " + text);
  std::map<std::string, std::string> entries;
  for (const auto& entry : absl::StrSplit(text.substr(1), ';')) {
    const std::string item(entry);
    const auto equals = item.find('=');
    Check(equals != std::string::npos && equals > 0 && equals + 1 < item.size(), "Not a key=value entry: " + item);
    Check(
        item.find('=', equals + 1) == std::string::npos, "A value holds the separator the cropper splits at: " + item);
    Check(entries.emplace(item.substr(0, equals), item.substr(equals + 1)).second, "Repeated key in " + text);
  }
  return entries;
}
// The scale as the cropper reads it (playcropper.cpp, `scoreboard-scale`): a
// stream extraction that must consume the whole value.
double CropperScale(const std::string& value) {
  double scale = 0;
  std::istringstream input(value);
  Check(
      bool(input >> scale) && (input >> std::ws).eof() && std::isfinite(scale) && scale > 0,
      "The cropper would refuse the scale " + value);
  return scale;
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const std::filesystem::path directory = "/games/a game";
    const auto resolve = [&](const YAML::Node& game, const std::vector<std::string>& options = {}) {
      const auto config =
          hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), game, native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveScoreboardCropperProperties(*config, directory, 3840, 2160);
    };
    const auto saved = YAML::Load(
        "rink: {stitched_output_generation: saved, scoreboard: {perspective_polygon: "
        "[[100, 100], [300.25, 100], [12345.678, 200], [100, 200]]}}");

    // The structural file leaves the scoreboard on. Saved corners go to the
    // cropper with the sizes as configured, and name the output they belong to.
    auto result = resolve(saved);
    Check(result.ok(), result.status().ToString());
    auto entries = Entries(result->text);
    Check(
        !result->camera && result->saved_generation == "saved" && entries.size() == 8 &&
            entries.at("show-scoreboard") == "1" && entries.at("scoreboard-projected-width") == "%10" &&
            entries.at("scoreboard-projected-height") == "%20" && CropperScale(entries.at("scoreboard-scale")) == 1.0 &&
            entries.at("scoreboard-position") == "upper-left" && entries.at("scoreboard-flip-horizontal") == "0" &&
            entries.at("scoreboard-flip-vertical") == "0",
        "Baseline scoreboard properties changed: " + result->text);
    // Each coordinate reads back as the float that was saved.
    const std::vector<std::string> corners = absl::StrSplit(entries.at("scoreboard-perspective-polygon"), ',');
    const float expected[] = {100, 100, 300.25f, 100, 12345.678f, 200, 100, 200};
    Check(corners.size() == 8, "The polygon is not eight coordinates");
    for (size_t i = 0; i < 8; ++i)
      Check(std::stof(corners[i]) == expected[i], "A polygon coordinate lost precision: " + corners[i]);
    // Nothing reads this board, so the stitcher tones it with the rest of the panorama.
    Check(
        !result->panoramic_readings && result->stitcher.empty(),
        "Saved corners without a reader changed the stitcher's tone: " + result->stitcher);

    result = resolve(
        saved,
        {"rink.scoreboard.position=upper-right,rink.scoreboard.flip_horizontal=true,rink.scoreboard.scoreboard_scale=0.75",
         "rink.scoreboard.projected_width=480"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        entries.at("scoreboard-position") == "upper-right" && entries.at("scoreboard-flip-horizontal") == "1" &&
            entries.at("scoreboard-flip-vertical") == "0" && CropperScale(entries.at("scoreboard-scale")) == 0.75 &&
            entries.at("scoreboard-projected-width") == "480",
        "Placement, flip, scale or size options did not reach the cropper: " + result->text);

    // A scale the resolver accepts in a form the cropper's own parse does not
    // take still reaches the cropper as that number.
    for (const auto& [spelling, number] :
         {std::pair<std::string, double>{"0x1.8p-1", 0.75},
          {"7.5e-1", 0.75},
          {"0.1", 0.1},
          {"3", 3.0},
          {"0.12345678901234567", 0.12345678901234567}}) {
      result = resolve(saved, {"rink.scoreboard.scoreboard_scale=" + spelling});
      Check(result.ok(), result.status().ToString());
      Check(
          CropperScale(Entries(result->text).at("scoreboard-scale")) == number,
          "The cropper would not read the scale " + spelling + ": " + result->text);
    }

    // Nothing to draw: the switch is off and no other property is sent.
    auto unset = YAML::Clone(saved);
    unset["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    result = resolve(unset);
    Check(
        result.ok() && result->text == ";show-scoreboard=0" && !result->camera && result->saved_generation.empty(),
        "The unset polygon did not turn the scoreboard off");
    result = resolve(saved, {"pipeline.hmplaycropper.show-scoreboard=0"});
    Check(result.ok() && result->text == ";show-scoreboard=0", "The switch did not turn the scoreboard off");

    const auto layout = std::filesystem::absolute(
        std::filesystem::path(argv[1]).parent_path() / "scoreboard-layouts/city-national.json");
    std::ifstream file(layout);
    Check(file.good(), "Bundled scoreboard fixture is missing");
    const std::string profile(std::istreambuf_iterator<char>(file), {});
    auto reading = YAML::Clone(saved);
    reading["rink"]["scoreboard"]["readings"]["layout"] = layout.string();
    reading["rink"]["scoreboard"]["display"] = "both";
    result = resolve(reading, {"pipeline.hmplaycropper.show-scoreboard=0"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        result->panoramic_readings && result->saved_generation == "saved" && entries.at("show-scoreboard") == "0" &&
            entries.count("scoreboard-perspective-polygon"),
        "A hidden board must retain its reading clock and corners");
    // The reader samples those corners in the panorama, which this runner's stitcher tones. The
    // stitcher is given the same corners, as its one private entry, to leave them ungraded.
    const auto ungraded = Entries(result->stitcher);
    Check(
        ungraded.size() == 1 &&
            ungraded.at("scoreboard-ungraded-polygon") == entries.at("scoreboard-perspective-polygon"),
        "A board read in the panorama must reach the stitcher as the cropper's corners: " + result->stitcher);
    auto missing = YAML::Clone(reading);
    missing["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node();
    missing["rink"]["scoreboard"]["display"] = "generated";
    for (const char* visible : {"0", "1"}) {
      const auto incomplete = resolve(missing, {std::string("pipeline.hmplaycropper.show-scoreboard=") + visible});
      Check(!incomplete.ok() && absl::IsFailedPrecondition(incomplete.status()),
            "Explicit recognition without corners must report the missing calibration");
    }
    auto payload = hm::program::DecodeReadingProperty(entries.at("scoreboard-readings"));
    Check(
        payload.ok() && payload->display == hm::scoreboard::DisplayMode::kBoth && payload->profile == profile &&
            payload->sample_ms == 1000,
        "The cropper must receive exactly the admitted layout and interval");

    // The independent camera replaces the saved corners. Its settings travel as
    // one unpadded base64 value, which the cropper pads and decodes.
    auto camera = YAML::Clone(saved);
    camera["rink"]["scoreboard"]["camera"] = YAML::Load(
        "{enabled: true, files: [board.mp4], source_dimensions: [640, 320], "
        "polygon: [[0, 0], [639, 0], [639, 319], [0, 319]], start_offset: '-00:00:59.0000'}");
    result = resolve(camera);
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        result->camera && result->saved_generation.empty() && !entries.count("scoreboard-perspective-polygon") &&
            entries.at("show-scoreboard") == "1" && entries.at("scoreboard-projected-width") == "%10",
        "The scoreboard camera's properties changed: " + result->text);
    // A board read from its own camera is not read in the panorama, with a layout or without.
    auto camera_reading = YAML::Clone(camera);
    camera_reading["rink"]["scoreboard"]["readings"]["layout"] = layout.string();
    const auto read_by_camera = resolve(camera_reading);
    Check(read_by_camera.ok(), read_by_camera.status().ToString());
    Check(
        result->stitcher.empty() && read_by_camera->camera && read_by_camera->stitcher.empty(),
        "The scoreboard camera's board changed the stitcher's tone");

    // Playback of the panorama alone has no cropper, and its stitcher tones the panorama too. It
    // gets the entry a Program run gives its stitcher when the corners were saved for the output
    // it stitches, and none for another output, without a reader or for the scoreboard camera.
    const auto playback =
        [&](const YAML::Node& game, const std::string& generation, const std::vector<std::string>& options = {}) {
          const auto config =
              hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), game, native, options);
          Check(config.ok(), config.status().ToString());
          return hm::program::StitchedPlaybackUngradedCorners(*config, directory, 3840, 2160, generation);
        };
    const auto program_run = resolve(reading);
    Check(program_run.ok() && !program_run->stitcher.empty(), "The Program run of the reading game has no entry");
    Check(
        playback(reading, "saved") == program_run->stitcher,
        "Stitched playback of the output the corners were saved for must leave them ungraded as Program does: " +
            playback(reading, "saved"));
    Check(
        playback(reading, "another").empty() && playback(reading, "").empty(),
        "Stitched playback left corners ungraded that were saved for another stitched output");
    Check(
        playback(saved, "saved").empty() && playback(camera_reading, "saved").empty() &&
            playback(camera_reading, "").empty(),
        "Stitched playback changed the stitcher's tone for a board that is not read in the panorama");
    // Settings that stop a Program run do not stop this one: they give it no entry.
    Check(
        !resolve(missing).ok() && playback(missing, "saved").empty() &&
            !resolve(reading, {"rink.scoreboard.resize_filter=nearest"}).ok() &&
            playback(reading, "saved", {"rink.scoreboard.resize_filter=nearest"}).empty(),
        "Scoreboard settings a Program run refuses must give stitched playback no entry");
    auto encoded = entries.at("scoreboard-camera");
    while (encoded.size() % 4)
      encoded.push_back('=');
    std::string decoded;
    Check(absl::Base64Unescape(encoded, &decoded), "The camera settings are not base64");
    const auto prepared = YAML::Load(decoded);
    Check(
        prepared["game_directory"].as<std::string>() == directory.string() &&
            prepared["resize_filter"].as<std::string>() == "bilinear" && prepared["sharpen_amount"].as<double>() == 0 &&
            prepared["camera"]["enabled"].as<bool>() &&
            prepared["camera"]["files"][0].as<std::string>() == "board.mp4" &&
            prepared["camera"]["source_dimensions"].as<std::vector<int>>() == std::vector<int>{640, 320} &&
            prepared["camera"]["polygon"].as<std::vector<std::vector<int>>>() ==
                std::vector<std::vector<int>>{{0, 0}, {639, 0}, {639, 319}, {0, 319}} &&
            prepared["camera"]["start_offset"].as<std::string>() == "-00:00:59.0000" &&
            prepared["camera"]["queue_frames"].as<int>() ==
                baseline["rink"]["scoreboard"]["camera"]["queue_frames"].as<int>(),
        "The camera settings did not survive encoding: " + decoded);

    // The camera's timeline counts the first frame at or after the requested
    // start, on the game's clock. At 25 frames a second: a start of zero is
    // frame 0, also when a camera's saved start puts the first pair at 30 ms;
    // 20 ms and 40 ms are frame 1; a millisecond later is frame 2.
    using hm::program::ScoreboardCameraTimeline;
    Check(
        ScoreboardCameraTimeline(0, 25, 1) == ";scoreboard-camera-timeline=0,25,1" &&
            ScoreboardCameraTimeline(20'000'000, 25, 1) == ";scoreboard-camera-timeline=1,25,1" &&
            ScoreboardCameraTimeline(40'000'000, 25, 1) == ";scoreboard-camera-timeline=1,25,1" &&
            ScoreboardCameraTimeline(41'000'000, 25, 1) == ";scoreboard-camera-timeline=2,25,1",
        "The scoreboard camera's first frame is not the first at or after the start");
    // One minute into a 59.94 recording is between frames 3596 and 3597, and
    // ten hours in stays exact.
    Check(
        ScoreboardCameraTimeline(60'000'000'000, 60000, 1001) == ";scoreboard-camera-timeline=3597,60000,1001" &&
            ScoreboardCameraTimeline(36'000'000'000'000, 60000, 1001) ==
                ";scoreboard-camera-timeline=2157843,60000,1001",
        "The scoreboard camera's timeline lost precision");
    // The same timeline for the cropper's event at a seek, without the key.
    Check(
        hm::program::ScoreboardCameraTimelineValue(41'000'000, 25, 1) == "2,25,1" &&
            hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001) == "3597,60000,1001",
        "The scoreboard camera's timeline for a seek differs from the one at the start");
    // At a seek the frame is the first pair's and the pairs the seek's pair
    // lies after it: the place that was asked for does not enter it.
    Check(
        hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001, 0) == "3597,60000,1001" &&
            hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001, 2) == "3599,60000,1001",
        "The scoreboard camera's timeline at a seek is not the first pair's frame and the pairs on from it");

    // A zero sharpening spelled as the resolver takes it and the cropper does
    // not reaches the cropper as the number.
    result = resolve(camera, {"rink.scoreboard.sharpen_amount=0x0p0"});
    Check(result.ok(), result.status().ToString());
    encoded = Entries(result->text).at("scoreboard-camera");
    while (encoded.size() % 4)
      encoded.push_back('=');
    Check(absl::Base64Unescape(encoded, &decoded), "The camera settings are not base64");
    Check(
        YAML::Load(decoded)["sharpen_amount"].as<double>() == 0 &&
            YAML::Load(decoded)["resize_filter"].as<std::string>() == "bilinear",
        "The camera's filter settings did not reach the cropper as it reads them: " + decoded);

    // The cropper scales the scoreboard camera's size before it drops the
    // fraction: 0.125% of 2160 is 2.7, and three quarters of that is still two
    // pixels. For saved corners it drops the fraction first, and three quarters
    // of two pixels is too small. The adapter accepts and refuses with it.
    const std::vector<std::string> small = {
        "rink.scoreboard.projected_width=6,rink.scoreboard.projected_height=%0.125,rink.scoreboard.scoreboard_scale=0.75"};
    Check(
        resolve(camera, small).ok(),
        "A camera size the cropper draws was refused: " + resolve(camera, small).status().ToString());
    Check(!resolve(saved, small).ok(), "A saved-corner size the cropper refuses was accepted");

    // What the AMD scoreboard cannot do stays refused before anything starts.
    Check(!resolve(YAML::Node(YAML::NodeType::Map)).ok(), "A scoreboard without saved corners was accepted");
    Check(!resolve(saved, {"rink.scoreboard.resize_filter=nearest"}).ok(), "An unsupported filter was accepted");
    std::cout << "scoreboard cropper properties: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
