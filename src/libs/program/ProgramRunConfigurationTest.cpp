// The run configuration a telemetry recording stores.
#include <unistd.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "hstream/src/libs/program/ProgramRunConfiguration.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const auto user = YAML::Load("{rink: {camera: {zoom_in_aggressiveness: 37}}}");
    // The game names its telemetry directory by the older name, spelled with
    // underscores, and a game name of its own.
    const auto game = YAML::Load(
        "{game: {videos: {left: [left.mp4], right: [right.mp4]}}, rink: {stitched_output_generation: saved}, "
        "pipeline: {ds-playtracker: {private-properties: {telemetry_csv_dir: /configured, "
        "telemetry-game-id: configured-name, rink-camera-enable: false, "
        "rink-camera-game-directory: /an/older/game}}}}");
    const auto configuration =
        hm::config::ResolveProgramConfiguration(baseline, user, game, native, {"video_out.tone.exposure=1.25"});
    Check(configuration.ok(), configuration.status().ToString());
    // Larger than a signed 32-bit and a 53-bit float can hold: both must read back whole.
    const uint64_t start = 3723000000123ull, left = 41708333ull, right = (1ull << 60) + 7;
    hm::program::ProgramRunRecord record;
    record.start_ns = start;
    record.camera_start_ns = {left, right};
    record.telemetry_directory = "/in/effect";
    record.telemetry_game_id = "the game";
    record.application_file = "/configs/app.yaml";
    record.camera_file = "/configs/camera.yaml";
    record.inference_file = "/configs/detector.yaml";
    auto archive = hm::program::ProgramRunConfiguration(*configuration, game, record);
    hm::program::SetFirstSampleTime(archive, start + 8904171);
    // The play tracker stores the archive's text. What a reader gets is that text parsed again.
    const auto read = YAML::Load(YAML::Dump(archive));

    // The play tracker refuses an archive without these two.
    Check(read["schema"].as<std::string>() == "hstream-run-configuration-v1", "The schema name changed");
    Check(read["resolved"].IsMap(), "The resolved settings are missing");
    // The resolved settings are the launch's, with each layer's choice in place.
    const auto resolved = read["resolved"];
    Check(resolved["rink"]["camera"]["zoom_in_aggressiveness"].as<int>() == 37, "The user's setting is missing");
    Check(resolved["video_out"]["tone"]["exposure"].as<std::string>() == "1.25", "The launch's option is missing");
    Check(resolved["rink"]["stitched_output_generation"].as<std::string>() == "saved", "The game's output is missing");
    Check(
        resolved["game"]["videos"]["left"].size() == 1 &&
            resolved["game"]["videos"]["left"][0].as<std::string>() == "left.mp4" &&
            resolved["game"]["videos"]["right"][0].as<std::string>() == "right.mp4",
        "The game's videos changed");
    Check(resolved["pipeline"]["sink2"]["type"].as<int>() == 3, "The structural settings are missing");
    // What the NVIDIA application compares when it looks for a recording of the game.
    Check(
        resolved["pipeline"]["hmstitcher"]["left-frame-offset-ns"].as<uint64_t>() == left &&
            resolved["pipeline"]["hmstitcher"]["right-frame-offset-ns"].as<uint64_t>() == right,
        "A camera's start changed");
    // The requested start, and the time of the first sample, which lies after it.
    Check(read["launch"]["start-time-ns"].as<uint64_t>() == start, "The run's start changed");
    Check(
        read["launch"]["first-sample-time-ns"].as<uint64_t>() == start + 8904171, "The first sample's time is missing");
    Check(
        read["launch"]["stage-index"].as<int>() == 0 && !read["launch"]["ui-preview"].as<bool>(),
        "The launch record changed");
    const auto files = read["launch"]["configuration-files"];
    Check(
        files.size() == 3 && files["application"].as<std::string>() == "/configs/app.yaml" &&
            files["play-tracker"].as<std::string>() == "/configs/camera.yaml" &&
            files["detector"].as<std::string>() == "/configs/detector.yaml",
        "The files the launch read are not named by role");
    // The telemetry directory and name in effect, under their two spellings
    // alone. Another private setting stays.
    const auto tracker = resolved["pipeline"]["ds-playtracker"]["private-properties"];
    Check(
        tracker["telemetry-db-dir"].as<std::string>() == "/in/effect" &&
            tracker["telemetry-game-id"].as<std::string>() == "the game" && !tracker["telemetry_csv_dir"].IsDefined() &&
            !tracker["rink-camera-enable"].as<bool>(),
        "The resolved settings do not carry the telemetry directory and name in effect");
    // This run gave the play tracker no game directory, so the configured one is not among what it used.
    Check(
        !tracker["rink-camera-game-directory"].IsDefined(),
        "The resolved settings name a game directory the run did not give the play tracker");

    // Each layer is archived by itself, as it was before the merge.
    const auto layers = read["input-layers"];
    Check(layers.size() == 4, "Expected four layers");
    // The baseline and the structural file each name a detector file. The
    // defaults are the baseline's settings over the structural file's.
    Check(
        baseline["pipeline"]["primary-gie"]["config-file"].as<std::string>() !=
            native["primary-gie"]["config-file"].as<std::string>(),
        "The baseline and the structural file no longer disagree on the detector file");
    Check(
        layers["defaults"]["telemetry"]["enabled"].as<bool>() && layers["defaults"]["pipeline"]["sink2"].IsMap() &&
            layers["defaults"]["pipeline"]["primary-gie"]["config-file"].as<std::string>() ==
                baseline["pipeline"]["primary-gie"]["config-file"].as<std::string>(),
        "The defaults are not the baseline over the structural file");
    Check(
        !layers["defaults"]["rink"]["stitched_output_generation"].IsDefined() &&
            layers["defaults"]["rink"]["camera"]["zoom_in_aggressiveness"].as<int>() != 37,
        "A later layer leaked into the defaults");
    Check(
        layers["user"].size() == 1 && layers["user"]["rink"]["camera"]["zoom_in_aggressiveness"].as<int>() == 37,
        "The user layer changed");
    // The game layer keeps what the game configured, the telemetry directory under its own spelling too.
    Check(
        layers["game"].size() == 3 && layers["game"]["game"]["videos"]["right"][0].as<std::string>() == "right.mp4" &&
            layers["game"]["rink"]["stitched_output_generation"].as<std::string>() == "saved" &&
            layers["game"]["pipeline"]["ds-playtracker"]["private-properties"]["telemetry_csv_dir"].as<std::string>() ==
                "/configured" &&
            layers["game"]["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-game-id"].as<std::string>() ==
                "configured-name" &&
            layers["game"]["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-game-directory"]
                    .as<std::string>() == "/an/older/game",
        "The game layer changed");
    Check(
        layers["launch"].size() == 1 && layers["launch"]["video_out"]["tone"]["exposure"].as<std::string>() == "1.25",
        "The launch layer is not the options");
    Check(
        read["game-at-launch"].size() == 3 &&
            read["game-at-launch"]["game"]["videos"]["left"][0].as<std::string>() == "left.mp4",
        "The saved game changed");

    // The archive owns its values: the caller's configuration is left as it was.
    Check(
        !configuration->values["pipeline"]["hmstitcher"]["left-frame-offset-ns"].IsDefined() &&
            configuration->values["pipeline"]["ds-playtracker"]["private-properties"]["telemetry_csv_dir"]
                    .as<std::string>() == "/configured",
        "The archive wrote into the launch's configuration");

    // A direct run that configures no game name leaves the play tracker to
    // name the database, and the archive names none.
    record.telemetry_game_id.clear();
    const auto unnamed = YAML::Load(YAML::Dump(hm::program::ProgramRunConfiguration(*configuration, game, record)));
    Check(
        !unnamed["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-game-id"].IsDefined() &&
            !unnamed["launch"]["first-sample-time-ns"].IsDefined(),
        "An archive named a game or a first sample it was not given");

    // A run that frames by the rink map gives the play tracker the game's
    // directory. The resolved settings hold that one, and the game layer what
    // the game configured.
    record.rink_camera_directory = "/the/game";
    const auto framed = YAML::Load(YAML::Dump(hm::program::ProgramRunConfiguration(*configuration, game, record)));
    Check(
        framed["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-game-directory"]
                    .as<std::string>() == "/the/game" &&
            framed["input-layers"]["game"]["pipeline"]["ds-playtracker"]["private-properties"]
                  ["rink-camera-game-directory"]
                      .as<std::string>() == "/an/older/game",
        "A framed run's archive does not hold the game directory the play tracker was given");

    // A camera's saved start is a count of its own frames, fractions included,
    // in whole nanoseconds of its own clock: truncated, at each camera's rate.
    using hm::program::CameraStartNs;
    Check(
        CameraStartNs(0, 60000, 1001).value() == 0 && CameraStartNs(2.5, 60000, 1001).value() == 41708333 &&
            CameraStartNs(1.062687, 30000, 1001).value() == 35458322 &&
            CameraStartNs(1.0 / 3, 25, 1).value() == 13333333,
        "A camera's start in nanoseconds changed");
    Check(
        absl::IsOutOfRange(CameraStartNs(-0.5, 25, 1).status()) &&
            absl::IsOutOfRange(CameraStartNs(1e30, 25, 1).status()) &&
            absl::IsInvalidArgument(CameraStartNs(1, 0, 1).status()) &&
            absl::IsInvalidArgument(CameraStartNs(1, 25, 0).status()),
        "A camera start outside the clock, or without a rate, was accepted");

    // The archive's list of configuration files holds what the launch parsed:
    // an entry read again from a changed file, an entry for a file since
    // removed, and a file the list did not have.
    auto listed = YAML::Load(
        "[{path: /configs/app.yaml, status: captured, contents: changed since}, "
        "{path: /configs/camera.yaml, status: not-found}, "
        "{path: /configs/other.yaml, status: captured, contents: other}]");
    hm::program::UseLaunchTexts(
        listed,
        {{"/configs/sub/../app.yaml", "as parsed"},
         {"/configs/camera.yaml", "camera"},
         {"/configs/detector.yaml", "detector"}});
    Check(listed.size() == 4, "A launch text was not matched by its path, or not added");
    const auto entry = [&](const std::string& file) {
      for (const auto& candidate : listed)
        if (candidate["path"].as<std::string>() == file)
          return candidate;
      throw std::runtime_error("No entry for " + file);
    };
    Check(
        entry("/configs/app.yaml")["contents"].as<std::string>() == "as parsed" &&
            entry("/configs/camera.yaml")["contents"].as<std::string>() == "camera" &&
            entry("/configs/camera.yaml")["status"].as<std::string>() == "captured" &&
            entry("/configs/detector.yaml")["contents"].as<std::string>() == "detector" &&
            entry("/configs/detector.yaml")["status"].as<std::string>() == "captured" &&
            entry("/configs/other.yaml")["contents"].as<std::string>() == "other",
        "The list does not hold the launch's texts");

    // A structural file in a runfiles tree names the detector's file beside
    // itself, through a link, and the launch names the file the link leads to.
    // That is one file: the list holds it once, under the launch's path, with
    // the launch's text. A file of the same name elsewhere is another file,
    // and stays. So does a link of another name to the launch's file: a
    // configuration that names the link is looked up under the link's name.
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("run-configuration-test-" + std::to_string(::getpid()));
    fs::remove_all(root);
    fs::create_directories(root / "real");
    fs::create_directories(root / "elsewhere");
    fs::create_directory_symlink(root / "real", root / "linked");
    for (const auto& file : {root / "real" / "detector.yaml", root / "elsewhere" / "detector.yaml"})
      std::ofstream(file) << "on disk";
    fs::create_symlink(root / "real" / "detector.yaml", root / "real" / "current.yaml");
    YAML::Node linked(YAML::NodeType::Sequence);
    for (const auto& file :
         {root / "linked" / "detector.yaml",
          root / "real" / "detector.yaml",
          root / "elsewhere" / "detector.yaml",
          root / "real" / "current.yaml"}) {
      YAML::Node listed_file;
      listed_file["path"] = file.string();
      listed_file["status"] = "captured";
      listed_file["contents"] = "on disk";
      linked.push_back(listed_file);
    }
    hm::program::UseLaunchTexts(linked, {{root / "real" / "detector.yaml", "as parsed"}});
    std::vector<std::string> paths;
    for (const auto& candidate : linked)
      paths.push_back(candidate["path"].as<std::string>());
    const bool once = paths.size() >= 2 && paths[0] == (root / "real" / "detector.yaml").string() &&
        paths[1] == (root / "elsewhere" / "detector.yaml").string() &&
        std::count(paths.begin(), paths.end(), (root / "linked" / "detector.yaml").string()) == 0;
    const bool parsed = once && linked[0]["contents"].as<std::string>() == "as parsed" &&
        linked[1]["contents"].as<std::string>() == "on disk";
    const bool other_name = paths.size() == 3 && paths[2] == (root / "real" / "current.yaml").string() &&
        linked[2]["contents"].as<std::string>() == "on disk";
    fs::remove_all(root);
    Check(once, "A file the list also held through a link is not listed once, under the launch's path");
    Check(parsed, "The file listed once does not hold the launch's text, or another file's text changed");
    Check(other_name, "A link of another name to the launch's file is not kept as it was listed");
    std::cout << "program run configuration: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
