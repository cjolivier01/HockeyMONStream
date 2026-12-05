// What a launch's scoreboard settings become for the shared play cropper.
#include <iostream>
#include <map>
#include <stdexcept>

#include "absl/strings/escaping.h"
#include "absl/strings/str_split.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"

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
            entries.at("scoreboard-projected-height") == "%20" && entries.at("scoreboard-scale") == "1.0" &&
            entries.at("scoreboard-position") == "upper-left" && entries.at("scoreboard-flip-horizontal") == "0" &&
            entries.at("scoreboard-flip-vertical") == "0",
        "Baseline scoreboard properties changed: " + result->text);
    // Each coordinate reads back as the float that was saved.
    const std::vector<std::string> corners = absl::StrSplit(entries.at("scoreboard-perspective-polygon"), ',');
    const float expected[] = {100, 100, 300.25f, 100, 12345.678f, 200, 100, 200};
    Check(corners.size() == 8, "The polygon is not eight coordinates");
    for (size_t i = 0; i < 8; ++i)
      Check(std::stof(corners[i]) == expected[i], "A polygon coordinate lost precision: " + corners[i]);

    result = resolve(
        saved,
        {"rink.scoreboard.position=upper-right,rink.scoreboard.flip_horizontal=true,rink.scoreboard.scoreboard_scale=0.75",
         "rink.scoreboard.projected_width=480"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        entries.at("scoreboard-position") == "upper-right" && entries.at("scoreboard-flip-horizontal") == "1" &&
            entries.at("scoreboard-flip-vertical") == "0" && entries.at("scoreboard-scale") == "0.75" &&
            entries.at("scoreboard-projected-width") == "480",
        "Placement, flip, scale or size options did not reach the cropper: " + result->text);

    // Nothing to draw: the switch is off and no other property is sent.
    auto unset = YAML::Clone(saved);
    unset["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    result = resolve(unset);
    Check(
        result.ok() && result->text == ";show-scoreboard=0" && !result->camera && result->saved_generation.empty(),
        "The unset polygon did not turn the scoreboard off");
    result = resolve(saved, {"pipeline.hmplaycropper.show-scoreboard=0"});
    Check(result.ok() && result->text == ";show-scoreboard=0", "The switch did not turn the scoreboard off");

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
            prepared["camera"]["start_offset"].as<std::string>() == "-00:00:59.0000" &&
            prepared["camera"]["queue_frames"].as<int>() ==
                baseline["rink"]["scoreboard"]["camera"]["queue_frames"].as<int>(),
        "The camera settings did not survive encoding: " + decoded);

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
