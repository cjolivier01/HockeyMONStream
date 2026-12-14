#include "hstream/src/libs/stitching/VideoDiscovery.h"

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
absl::Status Validate(const std::vector<std::string>& left, const std::vector<std::string>& right) {
  return hm::stitching::ValidateCameraChapters({{"left", left}, {"right", right}});
}
} // namespace

int main() {
  try {
    const std::vector<std::string> left{"left/GX010011.MP4", "left/GX020011.MP4", "left/GX030011.MP4"};
    const std::vector<std::string> right{"right/GH010022.MP4", "right/GH020022.MP4", "right/GH030022.MP4"};
    Check(Validate(left, right).ok(), "Different camera recording IDs must be accepted");
    Check(!Validate(left, {right[1], right[2]}).ok(), "Missing first chapter must be diagnosed");
    Check(
        !hm::stitching::ValidateCameraChapters({{"a", {left[0]}}, {"b", left}, {"c", {right[0], right[2]}}}).ok(),
        "A shorter first camera must not hide gaps between later cameras");
    const auto gap = Validate(left, {right[0], right[2]});
    Check(
        !gap.ok() && gap.message().find("Camera right is missing GoPro chapter 2") != std::string::npos &&
            gap.message().find("GX020011.MP4") != std::string::npos,
        "Missing middle chapter must identify camera, chapter and peer filename");
    Check(!Validate({left[0], left[2]}, right).ok(), "Missing left-camera chapter must be rejected");
    Check(Validate(left, {right[0], right[1]}).ok(), "Shorter trailing right-camera list must be accepted");
    Check(Validate({left[0], left[1]}, right).ok(), "Shorter trailing left-camera list must be accepted");
    Check(
        Validate({left[0], left[2]}, {right[0], right[2]}).ok(),
        "Matching gaps do not establish a missing peer chapter");
    Check(
        !Validate({left[0], left[2], "GX040011.MP4"}, {right[0], right[1], "GH040022.MP4"}).ok(),
        "Equal counts with different internal gaps must be rejected");
    Check(
        Validate({"clip-a.mp4", "clip-b.mp4"}, {"clip.mp4"}).ok(), "Arbitrary MP4 boundaries must remain independent");
    Check(
        Validate(left, {"VID_20260101_120000_001.MP4"}).ok(),
        "Different naming schemes must not imply matching chapters");
    Check(
        !Validate(
             {"VID_20260101_120000_001.MP4", "VID_20260101_120000_002.MP4", "VID_20260101_120000_003.MP4"},
             {"VID_20260101_130000_001.MP4", "VID_20260101_130000_003.MP4"})
             .ok(),
        "Insta360 middle chapters must be checked across camera timestamps");
    Check(
        !Validate({"left-2.mp4", "left-10.mp4", "left-12.mp4"}, {"right-2.mp4", "right-12.mp4"}).ok(),
        "Numbered parts must compare numeric chapter identities");
    Check(
        Validate({"left-2.mp4", "left-10.mp4"}, {"right-2.mp4"}).ok(),
        "Extra trailing numbered parts must be accepted");
    Check(
        !Validate(
             {"GX010001.MP4", "GX020001.MP4", "GX030001.MP4", "GX010002.MP4"},
             {"GH010011.MP4", "GH030011.MP4", "GH010012.MP4", "GH020012.MP4"})
             .ok(),
        "A later recording must not hide an earlier recording's missing chapter");
    Check(
        Validate({left[2], left[0], left[1]}, {right[2], right[1], right[0]}).ok(),
        "Input order must not change validation");
    char directory[] = "/tmp/hstream-chapters-XXXXXX";
    Check(mkdtemp(directory), "Cannot create discovery fixture");
    const std::filesystem::path root(directory);
    for (const auto& relative :
         {"cam1/GX010001.MP4", "cam1/GX020001.MP4", "cam1/GX030001.MP4", "cam2/GX010002.MP4", "cam2/GX030002.MP4"}) {
      const auto file = root / relative;
      std::filesystem::create_directories(file.parent_path());
      std::ofstream(file).put('x');
    }
    const auto discovered = hm::stitching::get_available_videos(directory);
    Check(discovered.ok(), "Cannot discover camera directories: " + discovered.status().ToString());
    Check(
        !hm::stitching::ValidateDiscoveredCameraChapters(*discovered).ok(),
        "Renumbered Auto maps must retain filename gap detection");
    auto ignored_output = *discovered;
    ignored_output.erase("cam2");
    ignored_output["stitched"] = {{1, "GX010009.MP4"}, {3, "GX030009.MP4"}};
    Check(
        hm::stitching::ValidateDiscoveredCameraChapters(ignored_output).ok(),
        "Published output must not be treated as a camera");
    // Root Left/Right playlists own playback even beside unused vendor files.
    const auto selected_root = root / "selected";
    std::filesystem::create_directories(selected_root);
    for (const auto* file :
         {"left-1.mp4",
          "left-2.mp4",
          "left-3.mp4",
          "right-1.mp4",
          "right-2.mp4",
          "right-3.mp4",
          "GX010001.MP4",
          "GX020001.MP4",
          "GX030001.MP4",
          "GH010002.MP4",
          "GH030002.MP4"})
      std::ofstream(selected_root / file).put('x');
    auto selected = hm::stitching::get_available_videos(selected_root.string());
    Check(
        selected.ok() && hm::stitching::ValidateDiscoveredCameraChapters(*selected).ok(),
        "Unused vendor recordings must not warn when Left/Right own playback");
    std::filesystem::remove(selected_root / "right-2.mp4");
    selected = hm::stitching::get_available_videos(selected_root.string());
    Check(
        selected.ok() && !hm::stitching::ValidateDiscoveredCameraChapters(*selected).ok(),
        "Gaps in the selected Left/Right playlists must still warn");
    const auto standalone_root = root / "standalone";
    std::filesystem::create_directories(standalone_root / "cam1");
    std::filesystem::create_directories(standalone_root / "cam2");
    std::ofstream(standalone_root / "cam1/one.mp4").put('x');
    std::ofstream(standalone_root / "cam2/two.MP4").put('x');
    auto standalone = hm::stitching::get_available_videos(standalone_root.string());
    Check(standalone.ok() && standalone->size() == 2, "Unnumbered files must remain separate Auto cameras");
    Check(
        standalone->at("cam1").at(1) == (standalone_root / "cam1/one.mp4").string() &&
            standalone->at("cam2").at(1) == (standalone_root / "cam2/two.MP4").string() && !standalone->count("left") &&
            !standalone->count("right"),
        "Standalone discovery must preserve original filenames and leave orientation to rink inspection");
    const auto empty_config = YAML::Node(YAML::NodeType::Map);
    for (const auto* side : {"cam3", "cam4"}) {
      std::filesystem::create_directories(standalone_root / side);
      std::ofstream(standalone_root / side / "camera.mp4").put('x');
    }
    auto all_cameras = hm::stitching::SelectDecodePlaylists(standalone_root, empty_config);
    Check(all_cameras.ok() && all_cameras->size() == 4, "Decode must retain all four Auto cameras");
    auto scoreboard = YAML::Load("rink: {scoreboard: {camera: {files: [cam3/camera.mp4]}}}");
    auto game_cameras = hm::stitching::SelectDecodePlaylists(standalone_root, scoreboard);
    Check(game_cameras.ok() && game_cameras->size() == 3 && !game_cameras->count("cam3"), "Exclude scoreboard camera");
    auto roles = YAML::Load("hstream_ui: {video_roles: {left: [cam4/camera.mp4], right: [cam2/two.MP4]}}");
    auto chosen = hm::stitching::SelectDecodePlaylists(standalone_root, roles);
    Check(
        chosen.ok() && chosen->size() == 2 && chosen->at("left").at(1) == standalone_root / "cam4/camera.mp4",
        "Explicit camera selection must win over additional Auto candidates");
    const auto single_root = root / "single";
    std::filesystem::create_directories(single_root / "cam1");
    std::ofstream(single_root / "cam1/game.mp4").put('x');
    roles = YAML::Load("hstream_ui: {video_roles: {left: [cam1/game.mp4]}}");
    chosen = hm::stitching::SelectDecodePlaylists(single_root, roles);
    Check(chosen.ok() && chosen->size() == 1 && chosen->count("left"), "Retain an explicitly selected single camera");
    std::ofstream(single_root / "other.mp4").put('x');
    roles = YAML::Load("hstream_ui: {video_roles: {left: [other.mp4]}}");
    Check(!hm::stitching::SelectDecodePlaylists(single_root, roles).ok(), "Do not silently drop an unknown Auto camera");
    roles = YAML::Load("hstream_ui: {video_roles: {center: [cam1/game.mp4]}}");
    chosen = hm::stitching::SelectDecodePlaylists(single_root, roles);
    Check(chosen.ok() && chosen->size() == 1 && chosen->count("center"), "Count a discovered Center recording once");
    roles = YAML::Load("hstream_ui: {video_roles: {center: [_hockeymon/hstream-ui/center/panorama.mp4]}}");
    std::filesystem::create_directories(single_root / "_hockeymon/hstream-ui/center");
    std::ofstream(single_root / "_hockeymon/hstream-ui/center/panorama.mp4").put('x');
    std::filesystem::remove_all(single_root / "cam1");
    chosen = hm::stitching::SelectDecodePlaylists(single_root, roles);
    Check(chosen.ok() && chosen->size() == 1 && chosen->count("center"), "Retain a single Center recording");
    roles["hstream_ui"]["video_roles"]["left"].push_back("left.mp4");
    roles["hstream_ui"]["video_roles"]["right"].push_back("right.mp4");
    chosen = hm::stitching::SelectDecodePlaylists(single_root, roles);
    Check(chosen.ok() && chosen->size() == 3 && chosen->count("center"), "Retain Left, Center and Right imports");
    auto root_pair = hm::stitching::SelectDecodePlaylists(selected_root, empty_config);
    Check(
        root_pair.ok() && root_pair->size() == 2 && root_pair->count("left") && root_pair->count("right"),
        "Named Left/Right playlists own the selected pair beside vendor files");
    std::ofstream(standalone_root / "cam1/extra.mp4").put('x');
    Check(
        !hm::stitching::get_available_videos(standalone_root.string()).ok(),
        "Several unnumbered files in one camera directory must not acquire an invented chapter order");
    for (const auto* name : {"clip1.mp4", "clip-01.mov", "clip_2.MP4", "notes.txt"})
      Check(!hm::stitching::IsStandaloneCameraFile(name), "Ambiguous numbered filenames must not be standalone");
    const auto outputs_root = root / "outputs";
    std::filesystem::create_directories(outputs_root);
    std::ofstream(outputs_root / "one.mp4").put('x');
    auto outputs = hm::stitching::get_available_videos(outputs_root.string());
    Check(outputs.ok() && outputs->empty(), "Arbitrary root outputs must not become camera inputs");
    const auto auxiliary_root = root / "auxiliary";
    for (int camera = 1; camera <= 3; ++camera) {
      const auto directory = auxiliary_root / ("cam" + std::to_string(camera));
      std::filesystem::create_directories(directory);
      std::ofstream(directory / "clip.mp4").put('x');
    }
    std::filesystem::create_directories(auxiliary_root / "_hockeymon");
    const auto settings = auxiliary_root / "_hockeymon/config.yaml";
    std::ofstream(settings) << "rink: {scoreboard: {camera: {enabled: true, files: [cam3/clip.mp4]}}}\n";
    auto auxiliary = hm::stitching::get_available_videos(auxiliary_root.string());
    Check(
        auxiliary.ok() && auxiliary->size() == 2 && !auxiliary->count("cam3"),
        "Scoreboard-only camera entered automatic stitching discovery");
    auto override = YAML::Load("rink: {scoreboard: {camera: {enabled: false}}}");
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string(), false, &override);
    Check(
        auxiliary.ok() && auxiliary->size() == 3,
        "An override without scoreboard files did not restore ordinary discovery");
    override["rink"]["scoreboard"]["camera"]["files"].push_back("cam3/clip.mp4");
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string(), false, &override);
    Check(
        auxiliary.ok() && auxiliary->size() == 2 && !auxiliary->count("cam3"),
        "Disabling the overlay turned its recording into a game camera");
    override = YAML::Load("rink: {scoreboard: {camera: {enabled: true, files: []}}}");
    override["rink"]["scoreboard"]["camera"]["files"].push_back((auxiliary_root / "cam2/../cam3/clip.mp4").string());
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string(), false, &override);
    Check(
        auxiliary.ok() && auxiliary->size() == 2 && !auxiliary->count("cam3"),
        "Equivalent absolute scoreboard path entered stitching discovery");
    std::ofstream(auxiliary_root / "cam3/game.mp4").put('x');
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string());
    Check(
        auxiliary.ok() && auxiliary->size() == 3 && auxiliary->at("cam3").size() == 1 &&
            auxiliary->at("cam3").at(1) == (auxiliary_root / "cam3/game.mp4").string(),
        "Excluded scoreboard recording made a standalone game camera ambiguous");
    std::filesystem::remove(auxiliary_root / "cam3/game.mp4");
    std::filesystem::remove_all(auxiliary_root / "cam1");
    std::filesystem::remove_all(auxiliary_root / "cam2");
    std::ofstream(auxiliary_root / "left.mp4").put('x');
    std::ofstream(auxiliary_root / "right.mp4").put('x');
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string());
    Check(
        auxiliary.ok() && auxiliary->size() == 2 && auxiliary->count("left") && auxiliary->count("right"),
        "A scoreboard-only cam directory hid the root Left/Right game cameras");
    override["rink"]["scoreboard"]["camera"]["enabled"] = false;
    auxiliary = hm::stitching::get_available_videos(auxiliary_root.string(), false, &override);
    Check(
        auxiliary.ok() && auxiliary->count("left") && auxiliary->count("right") && auxiliary->size() == 2,
        "A disabled scoreboard-only directory hid the root game cameras");
    std::filesystem::remove_all(root);
    std::cout << "Camera chapter validation passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
